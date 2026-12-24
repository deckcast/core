// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>

#include <deckcast/disc_jobs/ctdb.hpp>

namespace dc::disc_jobs {
namespace {

/// The answer of the CTDB server for the six-track example disc of the MusicBrainz documentation.
constexpr const char* kAnswer =
    R"(<ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#" xmlns:ext="http://db.cuetools.net/ns/ext-1.0#">
 <entry confidence="1" crc32="b5c5fa8d" hasparity="http://p.cuetools.net/2939607" id="2939607" npar="8" stride="5880" syndrome="nfsnd6O58mHhWGIV4e34Hw==" toc="0:15213:32164:46442:63264:80339:95312" trackcrcs="3298fe20 3dc1e331 1b4e5c2f c53aed1d 42680a2c f3d1d397" />
 <metadata />
</ctdb>)";

/// Makes a TOC with tracks at the starts and a lead-out.
cd::Toc make_toc(const std::vector<s32>& starts, s32 leadout) {
    cd::Toc toc;
    int number = 1;
    for (const auto lba : starts) {
        cd::TocTrack t;
        t.number = number++;
        t.lba = lba;
        toc.tracks.push_back(t);
    }
    toc.leadout = leadout;
    return toc;
}

/// An HTTP client that gives prepared responses in order (the last one again when there are no
/// more) and keeps the requests.
class FakeHttp final : public net::HttpClient {
public:
    /// Gives the next prepared response and keeps the request.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        url = request.url;
        requests.push_back(request);
        if (!queue.empty()) {
            response = queue.front();
            queue.erase(queue.begin());
        }
        return response;
    }
    net::HttpResponse response;
    std::vector<net::HttpResponse> queue;
    std::vector<net::HttpRequest> requests;
    std::string url;
};

/// Gives the value of a header of a request, or empty.
std::string header(const net::HttpRequest& request, std::string_view name) {
    for (const auto& [key, value] : request.headers) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

/// Makes a full submission of a short disc: 16 rows of repair data and the fields.
cd::CtdbSubmission full_submission() {
    const auto toc = make_toc({0, 300}, 700);
    cd::CtdbAccumulator acc(toc, true);
    std::vector<u8> audio(700 * cd::sector_bytes);
    for (usize i = 0; i < audio.size(); ++i) {
        audio[i] = static_cast<u8>(i * 7U + i / 1000U);
    }
    acc.add(audio);
    cd::CtdbSubmitInfo info;
    info.user_id = "test";
    info.parity_file = true;
    return acc.submission({}, info).value();
}

/// Checks a found disc, a disc that is not in the database and a server error.
TEST(Ctdb, FetchFoundMissingAndError) {
    const auto toc = make_toc({0, 15213, 32164, 46442, 63264, 80339}, 95312);
    FakeHttp http;
    http.response.status = 200;
    http.response.body = kAnswer;
    auto found = fetch_ctdb(http, toc);
    ASSERT_TRUE(found.ok());
    EXPECT_TRUE(found.value().found);
    EXPECT_NE(http.url.find("toc=0:15213:32164:46442:63264:80339:95312"), std::string::npos);
    http.response.status = 404;
    http.response.body = "Not Found";
    auto missing = fetch_ctdb(http, toc);
    ASSERT_TRUE(missing.ok());
    EXPECT_FALSE(missing.value().found);
    http.response.status = 503;
    EXPECT_EQ(fetch_ctdb(http, toc).error().code, ErrorCode::io);
}

/// Checks the Range request of the repair data, a server that sends the whole file, and the failures.
TEST(Ctdb, FetchParity) {
    cd::CtdbEntry entry;
    FakeHttp http;
    EXPECT_EQ(fetch_ctdb_parity(http, entry, 4).error().code, ErrorCode::invalid_argument);
    entry.parity_url = "http://p.cuetools.net/2939607";
    http.response.status = 206;
    http.response.body.assign(static_cast<usize>(cd::ctdb_parity_bytes(4)), 'x');
    auto four = fetch_ctdb_parity(http, entry, 4);
    ASSERT_TRUE(four.ok());
    EXPECT_EQ(four.value().size(), static_cast<usize>(cd::ctdb_parity_bytes(4)));
    EXPECT_EQ(http.url, entry.parity_url);
    EXPECT_EQ(header(http.requests.back(), "Range"), "bytes=0-" + std::to_string(cd::ctdb_parity_bytes(4) - 1));
    http.response.status = 200;
    http.response.body.assign(static_cast<usize>(cd::ctdb_parity_bytes(16)), 'y');
    auto whole = fetch_ctdb_parity(http, entry, 8);
    ASSERT_TRUE(whole.ok());
    EXPECT_EQ(whole.value().size(), static_cast<usize>(cd::ctdb_parity_bytes(8)));
    EXPECT_EQ(fetch_ctdb_parity(http, entry, 16).value().size(), static_cast<usize>(cd::ctdb_parity_bytes(16)));
    http.response.body.resize(100);
    EXPECT_EQ(fetch_ctdb_parity(http, entry, 4).error().code, ErrorCode::parse);
    http.response.status = 404;
    EXPECT_EQ(fetch_ctdb_parity(http, entry, 4).error().code, ErrorCode::io);
}

/// Checks a submission that CTDB takes at once, and one that needs the repair data. No data goes to
/// the real server: the HTTP client is a fake.
TEST(Ctdb, Submit) {
    const auto full = full_submission();
    FakeHttp http;
    http.response.status = 200;
    http.response.body = R"(<ctdb status="success" message="ok"/>)";
    auto once = submit_ctdb(http, full, "Boundary0123456789abcdef");
    ASSERT_TRUE(once.ok()) << once.error().message;
    EXPECT_EQ(once.value().result.status, "success");
    EXPECT_EQ(once.value().npar, 0);
    ASSERT_EQ(http.requests.size(), 1U);
    const auto& first = http.requests[0];
    EXPECT_EQ(first.method, "POST");
    EXPECT_EQ(first.url, cd::ctdb_submit_url());
    EXPECT_EQ(header(first, "Content-Type"), "multipart/form-data; boundary=Boundary0123456789abcdef");
    EXPECT_EQ(first.body.find("data.bin"), std::string::npos);
    EXPECT_NE(first.body.find("name=\"userid\"\r\n\r\ntest\r\n"), std::string::npos);

    http.requests.clear();
    net::HttpResponse needed;
    needed.status = 200;
    needed.body = R"(<ctdb status="parity needed" npar="8" message="parity needed"/>)";
    net::HttpResponse done;
    done.status = 200;
    done.body = R"(<ctdb status="success" message="ok"/>)";
    http.queue = {needed, done};
    auto twice = submit_ctdb(http, full);
    ASSERT_TRUE(twice.ok()) << twice.error().message;
    EXPECT_EQ(twice.value().npar, 8);
    EXPECT_EQ(twice.value().result.status, "success");
    ASSERT_EQ(http.requests.size(), 2U);
    const auto boundary = header(http.requests[1], "Content-Type").substr(30);
    EXPECT_GE(boundary.size(), 20U);
    EXPECT_NE(http.requests[1].body.find("filename=\"data.bin\""), std::string::npos);
    EXPECT_NE(http.requests[1].body.find("name=\"npar\"\r\n\r\n8\r\n"), std::string::npos);
    EXPECT_GT(http.requests[1].body.size(), static_cast<usize>(cd::ctdb_parity_bytes(8)));
    EXPECT_LT(http.requests[1].body.size(), static_cast<usize>(cd::ctdb_parity_bytes(9)));

    http.queue.clear();
    http.response.status = 500;
    EXPECT_EQ(submit_ctdb(http, full).error().code, ErrorCode::io);
    http.response.status = 200;
    http.response.body = "<html>";
    EXPECT_EQ(submit_ctdb(http, full).error().code, ErrorCode::parse);
    EXPECT_EQ(submit_ctdb(http, cd::CtdbSubmission{}).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::disc_jobs

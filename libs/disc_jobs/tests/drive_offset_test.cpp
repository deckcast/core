// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>

#include <fstream>
#include <map>

#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/disc_jobs/drive_offset.hpp>
#include "emulated_disc.hpp"
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

/// Makes a drive offset list in the AccurateRip format: 69 bytes for each drive.
std::string make_list(const std::vector<std::pair<std::string, s16>>& drives) {
    std::string out;
    for (const auto& [name, offset] : drives) {
        std::string record(69, '\0');
        record[0] = static_cast<char>(static_cast<u16>(offset) & 0xFFU);
        record[1] = static_cast<char>(static_cast<u16>(offset) >> 8U);
        record.replace(2, name.size(), name);
        out += record;
    }
    return out;
}

/// An HTTP client that gives a prepared response and counts the requests.
class FakeHttp final : public net::HttpClient {
public:
    /// Gives the prepared response, or fails with io when fails is true.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        ++requests;
        url = request.url;
        if (fails) {
            return fail(ErrorCode::io, "No network");
        }
        return response;
    }
    net::HttpResponse response;
    std::string url;
    int requests{0};
    bool fails{false};
};

/// Checks the download, the cache file, an old cache when the server fails, and no list at all.
TEST(DriveOffset, ListAndCache) {
    test::TestDir dir;
    const auto cache = dir.path() / "cache" / "DriveOffsets.bin";
    FakeHttp http;
    http.response.status = 200;
    http.response.body = make_list({{"PLEXTOR  - DVDR   PX-716A", 30}, {"HL-DT-ST - DVDRAM GH24NSD1", 6}});

    auto first = load_drive_offsets(&http, cache);
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_EQ(first.value().size(), 2U);
    EXPECT_EQ(http.url, cd::drive_offsets_url());
    EXPECT_TRUE(std::filesystem::exists(cache));

    // A new cache file needs no request.
    http.fails = true;
    auto cached = load_drive_offsets(&http, cache);
    ASSERT_TRUE(cached.ok());
    EXPECT_EQ(http.requests, 1);
    EXPECT_EQ(cached.value().size(), 2U);

    // An old cache file is used when the server fails.
    auto old = load_drive_offsets(&http, cache, std::chrono::hours(0));
    ASSERT_TRUE(old.ok());
    EXPECT_EQ(http.requests, 2);

    // An old cache file is replaced when the server answers.
    http.fails = false;
    http.response.body = make_list({{"PLEXTOR  - DVDR   PX-716A", 30}});
    auto fresh = load_drive_offsets(&http, cache, std::chrono::hours(0));
    ASSERT_TRUE(fresh.ok());
    EXPECT_EQ(fresh.value().size(), 1U);
    EXPECT_EQ(load_drive_offsets(nullptr, cache).value().size(), 1U);

    // No file and no server.
    EXPECT_EQ(load_drive_offsets(nullptr, dir.path() / "none.bin").error().code, ErrorCode::not_found);
    http.fails = true;
    EXPECT_EQ(load_drive_offsets(&http, dir.path() / "none.bin").error().code, ErrorCode::io);
    http.fails = false;
    http.response.status = 500;
    EXPECT_EQ(fetch_drive_offsets(http).error().code, ErrorCode::io);

    cd::DriveIdentity drive;
    drive.vendor = "plextor";
    drive.product = "DVDR   PX-716A";
    EXPECT_EQ(drive_offset_of(fresh.value(), drive), 30);
    drive.product = "Other";
    EXPECT_FALSE(drive_offset_of(fresh.value(), drive).has_value());
    EXPECT_FALSE(drive_offset_of(fresh.value(), cd::DriveIdentity{}).has_value());
}

/// A reader that reads as a drive that needs a read offset correction: the rip of such a drive uses
/// raw sample j + correction as sample j, so raw byte p is disc byte p - 4 * correction.
class OffsetReader final : public cd::DiscReader {
public:
    /// Takes the disc and the correction that the drive needs.
    OffsetReader(const cd::test::EmulatedDisc& disc, s32 correction) : disc_(disc), correction_(correction) {}

    /// Gives the disc bytes moved by the correction.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override {
        const s64 first = s64{lba} * s64{cd::sector_bytes} - s64{correction_} * 4;
        for (usize i = 0; i < usize{count} * cd::sector_bytes; ++i) {
            audio[i] = disc_.byte_at(first + static_cast<s64>(i));
        }
        if (!c2.empty()) {
            std::fill(c2.begin(), c2.end(), u8{0});
        }
        return {};
    }

    /// Gives no C2 pointers.
    [[nodiscard]] bool has_c2() const noexcept override { return false; }

private:
    const cd::test::EmulatedDisc& disc_;
    s32 correction_;
};

/// Checks the key disc search: the vote is at the correction of the drive, and a disc that
/// AccurateRip does not have gives no votes.
TEST(DriveOffset, KeyDisc) {
    const cd::test::EmulatedDisc disc({0, 1000, 2000}, 3000);
    const auto info = identify_disc(disc.toc, {}, std::nullopt).value();
    AccurateRipData data;
    data.found = true;
    cd::AccurateRipEntry entry;
    entry.id = info.accuraterip;
    for (const auto& t : disc.toc.tracks) {
        const auto frame = disc.bytes((s64{t.lba} + 450) * s64{cd::sector_bytes}, 588 * 4);
        entry.tracks.push_back({4, 0, cd::frame_checksum(frame)});
    }
    data.entries.push_back(entry);

    for (const s32 correction : {0, 667, -1164}) {
        SCOPED_TRACE(correction);
        OffsetReader reader(disc, correction);
        auto votes = detect_offset_with_disc(reader, disc.toc, data);
        ASSERT_TRUE(votes.ok()) << votes.error().message;
        ASSERT_FALSE(votes.value().empty());
        EXPECT_EQ(votes.value().front().offset, correction);
        EXPECT_EQ(votes.value().front().tracks, 3);
    }
    OffsetReader reader(disc, 0);
    auto none = detect_offset_with_disc(reader, disc.toc, AccurateRipData{});
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());
}

/// Checks that the votes of key discs in more than one run give a decision, that a disc again
/// replaces its votes, and that another drive does not count.
TEST(DriveOffset, KeyDiscsInAFile) {
    test::TestDir dir;
    const auto file = dir.path() / "offset-votes.txt";
    auto one = add_key_disc(file, "PLEXTOR  - PX-716A", "disc-a", {{30, 3, 9}, {102, 1, 2}});
    ASSERT_TRUE(one.ok()) << one.error().message;
    EXPECT_FALSE(one.value().decision.found);
    EXPECT_EQ(one.value().discs, 1);
    auto other = add_key_disc(file, "OTHER    - DRIVE", "disc-b", {{6, 5, 5}});
    ASSERT_TRUE(other.ok());
    EXPECT_EQ(other.value().discs, 1);
    auto again = add_key_disc(file, "PLEXTOR  - PX-716A", "disc-a", {{30, 4, 9}});
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().discs, 1);
    auto two = add_key_disc(file, "PLEXTOR  - PX-716A", "disc-c", {{30, 5, 12}});
    ASSERT_TRUE(two.ok());
    EXPECT_EQ(two.value().discs, 2);
    EXPECT_TRUE(two.value().decision.found);
    EXPECT_EQ(two.value().decision.offset, 30);
    EXPECT_EQ(two.value().decision.discs, 2);
    EXPECT_EQ(two.value().decision.tracks, 9);
    ASSERT_FALSE(two.value().votes.empty());
    EXPECT_EQ(two.value().votes.front().offset, 30);
}

/// An HTTP client with a drive offset list and an AccurateRip answer. An empty answer gives HTTP status 404.
class SearchHttp final : public net::HttpClient {
public:
    /// Gives the body for the URL.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        net::HttpResponse response;
        response.body = request.url == cd::drive_offsets_url() ? list : accuraterip;
        response.status = response.body.empty() ? 404 : 200;
        return response;
    }
    std::string list;
    std::string accuraterip;
};

/// Writes the AccurateRip answer of a disc: one entry with the frame 450 checksum of each track.
std::string accuraterip_body(const cd::test::EmulatedDisc& disc, const cd::AccurateRipId& id) {
    std::string out;
    const auto put = [&out](u32 value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
        }
    };
    put(static_cast<u32>(disc.toc.tracks.size()), 1);
    put(id.id1, 4);
    put(id.id2, 4);
    put(id.freedb, 4);
    for (const auto& t : disc.toc.tracks) {
        put(4, 1);
        put(0, 4);
        put(cd::frame_checksum(disc.bytes((s64{t.lba} + 450) * s64{cd::sector_bytes}, 588 * 4)), 4);
    }
    return out;
}

/// Joins the lines of a search.
std::string text_of(const OffsetSearch& search) {
    std::string out;
    for (const auto& line : offset_search_lines(search)) {
        out += line + "\n";
    }
    return out;
}

/// Checks the whole search: the list and the key disc, a disc that AccurateRip does not have, a disc with no audio, and
/// no list.
TEST(DriveOffset, Search) {
    using KeyDisc = OffsetSearch::KeyDisc;
    const cd::test::EmulatedDisc disc({0, 1000, 2000}, 3000);
    auto info = identify_disc(disc.toc, {}, std::nullopt).value();
    info.drive.vendor = "PLEXTOR";
    info.drive.product = "DVDR   PX-716A";
    test::TestDir dir;
    const auto votes = dir.path() / "votes.txt";
    SearchHttp http;
    http.list = make_list({{"PLEXTOR  - DVDR   PX-716A", 30}});
    http.accuraterip = accuraterip_body(disc, info.accuraterip);
    OffsetReader reader(disc, 667);

    // One key disc does not decide, so the list gives the offset.
    auto found = find_read_offset(http, reader, info, dir.path() / "list.bin", votes);
    EXPECT_EQ(found.key_disc, KeyDisc::checked) << found.error;
    EXPECT_EQ(found.listed, 30);
    ASSERT_FALSE(found.votes.empty());
    EXPECT_EQ(found.votes.front().offset, 667);
    EXPECT_EQ(found.discs.discs, 1);
    EXPECT_FALSE(found.discs.decision.found);
    EXPECT_EQ(found.best(), 30);
    EXPECT_NE(text_of(found).find("Drive offset list: +30 samples"), std::string::npos);
    EXPECT_NE(text_of(found).find("Key disc: +667 samples"), std::string::npos);
    EXPECT_NE(text_of(found).find("not certain after 1 discs"), std::string::npos);

    // A second key disc decides, and its decision is before the list.
    ASSERT_TRUE(add_key_disc(votes, found.drive, "other-disc", {{667, 5, 12}}).ok());
    found = find_read_offset(http, reader, info, dir.path() / "list.bin", votes);
    EXPECT_EQ(found.best(), 667);
    EXPECT_NE(text_of(found).find("Read offset: +667 samples"), std::string::npos);

    http.accuraterip.clear();
    found = find_read_offset(http, reader, info, dir.path() / "list.bin", votes);
    EXPECT_EQ(found.key_disc, KeyDisc::unknown);
    EXPECT_EQ(found.best(), 30);
    EXPECT_NE(text_of(found).find("AccurateRip does not have this disc"), std::string::npos);

    // The server has no list and there is no cache file.
    http.list.clear();
    found = find_read_offset(http, reader, info, dir.path() / "none.bin", votes);
    EXPECT_FALSE(found.best().has_value());
    EXPECT_FALSE(found.list_error.empty());

    for (auto& t : info.toc.tracks) {
        t.audio = false;
    }
    found = find_read_offset(http, reader, info, dir.path() / "none.bin", votes);
    EXPECT_EQ(found.key_disc, KeyDisc::no_audio);
    EXPECT_NE(text_of(found).find("no audio track"), std::string::npos);
}

/// Checks the sign of an offset.
TEST(DriveOffset, SignedOffset) {
    EXPECT_EQ(signed_offset(30), "+30");
    EXPECT_EQ(signed_offset(0), "0");
    EXPECT_EQ(signed_offset(-1164), "-1164");
}

}  // namespace
}  // namespace dc::disc_jobs

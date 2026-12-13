// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_http.hpp"

#include <deckcast/net/acoustid.hpp>

#include <gtest/gtest.h>

namespace dc::net {
namespace {

using test::FakeHttpClient;
using test::request_header;

/// A lookup response with recordings and albums, in the form of the AcoustID examples. The data is invented.
constexpr const char* lookup_json = R"({
  "status": "ok",
  "results": [
    {"id": "aaaaaaaa-0000-0000-0000-000000000002", "score": 0.61},
    {"id": "aaaaaaaa-0000-0000-0000-000000000001", "score": 0.97,
     "recordings": [{"id": "rec-1", "title": "Deep Night", "duration": 201,
                     "artists": [{"id": "a1", "name": "Night Owl"}, {"id": "a2", "name": "Ada Vale"}],
                     "releasegroups": [{"id": "rg1", "type": "Single", "title": "Deep Night EP"}]},
                    {"id": "rec-2"}]}
  ]
})";

/// Gives the options of the tests.
AcoustIdOptions test_options() {
    AcoustIdOptions options;
    options.app_key = "app-key";
    options.user_key = "user-key";
    options.user_agent = "DeckCast-Test/1.0";
    options.base_url = "https://api.example.org/v2";
    options.interval = std::chrono::milliseconds(0);
    options.retry.max_attempts = 1;
    return options;
}

}  // namespace

/// A lookup sends the keys in headers and the fields in a form body, and gives the results best first.
TEST(AcoustId, LookupSendsKeysAndReadsResults) {
    FakeHttpClient http;
    http.add(200, lookup_json);
    AcoustIdClient client(http, test_options());
    const auto results = client.lookup("AQABz0qUkZ", 201);
    ASSERT_TRUE(results.ok()) << results.error().message;
    ASSERT_EQ(results.value().size(), 2U);
    const auto& best = results.value()[0];
    EXPECT_EQ(best.id, "aaaaaaaa-0000-0000-0000-000000000001");
    EXPECT_DOUBLE_EQ(best.score, 0.97);
    ASSERT_EQ(best.recordings.size(), 2U);
    EXPECT_EQ(best.recordings[0].title, "Deep Night");
    EXPECT_EQ(best.recordings[0].artist, "Night Owl, Ada Vale");
    EXPECT_EQ(best.recordings[0].duration_s, 201);
    EXPECT_EQ(best.recordings[0].release_groups, std::vector<std::string>{"Deep Night EP"});
    EXPECT_TRUE(results.value()[1].recordings.empty());

    ASSERT_EQ(http.requests.size(), 1U);
    const auto& request = http.requests[0];
    EXPECT_EQ(request.method, "POST");
    EXPECT_EQ(request.url, "https://api.example.org/v2/lookup");
    EXPECT_EQ(request_header(request, "Acoustid-App-Key"), "app-key");
    EXPECT_EQ(request_header(request, "Acoustid-User-Key"), "user-key");
    EXPECT_EQ(request_header(request, "User-Agent"), "DeckCast-Test/1.0");
    EXPECT_EQ(request.url.find("key"), std::string::npos);  // No key in the URL.
    EXPECT_NE(request.body.find("duration=201"), std::string::npos);
    EXPECT_NE(request.body.find("fingerprint=AQABz0qUkZ"), std::string::npos);
    EXPECT_NE(request.body.find("meta=recordings%20releasegroups%20compress"), std::string::npos);
}

/// The errors of the service give error codes; a missing or wrong user key asks for the user.
TEST(AcoustId, LookupErrors) {
    FakeHttpClient http;
    http.add(400, R"({"status":"error","error":{"code":21,"message":"user_key_required"}})");
    http.add(400, R"({"status":"error","error":{"code":6,"message":"invalid user API key"}})");
    http.add(400, R"({"status":"error","error":{"code":4,"message":"invalid API key"}})");
    http.add(429, R"({"status":"error","error":{"code":14,"message":"too_many_requests"}})");
    http.add(400, R"({"status":"error","error":{"code":3,"message":"invalid fingerprint"}})");
    http.add(500, "Internal error");
    http.add(200, R"({"status":"ok","results":[]})");
    AcoustIdClient client(http, test_options());

    auto result = client.lookup("AQAB", 100);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, ErrorCode::unsupported);
    EXPECT_TRUE(acoustid_needs_user(result.error()));
    result = client.lookup("AQAB", 100);
    EXPECT_TRUE(acoustid_needs_user(result.error()));
    result = client.lookup("AQAB", 100);
    EXPECT_EQ(result.error().code, ErrorCode::internal);
    EXPECT_FALSE(acoustid_needs_user(result.error()));
    result = client.lookup("AQAB", 100);
    EXPECT_EQ(result.error().code, ErrorCode::conflict);
    result = client.lookup("AQAB", 100);
    EXPECT_EQ(result.error().code, ErrorCode::invalid_argument);
    result = client.lookup("AQAB", 100);
    EXPECT_EQ(result.error().code, ErrorCode::io);
    result = client.lookup("AQAB", 100);
    ASSERT_TRUE(result.ok());
    EXPECT_TRUE(result.value().empty());

    EXPECT_EQ(client.lookup("", 100).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(client.lookup("AQAB", 0).error().code, ErrorCode::invalid_argument);
    AcoustIdOptions no_key = test_options();
    no_key.app_key.clear();
    AcoustIdClient without(http, no_key);
    EXPECT_EQ(without.lookup("AQAB", 100).error().code, ErrorCode::invalid_argument);
}

/// The connect flow: a link with a code, then the state of the key until the user approves.
TEST(AcoustId, ConnectsTheAccountOfTheUser) {
    FakeHttpClient http;
    http.add(200, R"({"status":"ok","user":{"apikey":"NewKey123","link":{"code":"WT14-9E3S",)"
                  R"("url":"https://acoustid.org/link?code=WT14-9E3S","expires":"2026-12-13T08:15:00+00:00"}}})");
    http.add(200, R"({"status":"ok","key":{"state":"pending","expires":"2026-12-13T08:15:00+00:00"}})");
    http.add(200, R"({"status":"ok","key":{"state":"approved"}})");
    http.add(200, R"({"status":"ok","key":{"state":"something new"}})");
    AcoustIdOptions options = test_options();
    options.user_key.clear();
    AcoustIdClient client(http, options);

    const auto link = client.request_link("booth-laptop");
    ASSERT_TRUE(link.ok()) << link.error().message;
    EXPECT_EQ(link.value().user_key, "NewKey123");
    EXPECT_EQ(link.value().code, "WT14-9E3S");
    EXPECT_EQ(link.value().url, "https://acoustid.org/link?code=WT14-9E3S");
    EXPECT_EQ(http.requests[0].url, "https://api.example.org/v2/user/request_link");
    EXPECT_NE(http.requests[0].body.find("device=booth-laptop"), std::string::npos);
    EXPECT_EQ(request_header(http.requests[0], "Acoustid-User-Key"), "");

    auto status = client.link_status(link.value().user_key);
    ASSERT_TRUE(status.ok()) << status.error().message;
    EXPECT_EQ(status.value().state, AcoustIdKeyState::pending);
    EXPECT_EQ(status.value().expires, "2026-12-13T08:15:00+00:00");
    EXPECT_EQ(request_header(http.requests[1], "Acoustid-User-Key"), "NewKey123");
    status = client.link_status(link.value().user_key);
    EXPECT_EQ(status.value().state, AcoustIdKeyState::approved);
    EXPECT_EQ(to_string(status.value().state), "approved");
    status = client.link_status(link.value().user_key);
    EXPECT_EQ(status.value().state, AcoustIdKeyState::unknown);
    EXPECT_EQ(client.link_status("").error().code, ErrorCode::invalid_argument);

    client.set_user_key(link.value().user_key);
    http.add(200, R"({"status":"ok","results":[]})");
    ASSERT_TRUE(client.lookup("AQAB", 100).ok());
    EXPECT_EQ(request_header(http.requests.back(), "Acoustid-User-Key"), "NewKey123");
}

/// The parser refuses text that is not a JSON object.
TEST(AcoustId, ParserRefusesOtherText) {
    EXPECT_EQ(parse_acoustid_lookup("not json").error().code, ErrorCode::parse);
    EXPECT_EQ(parse_acoustid_lookup("[1]").error().code, ErrorCode::parse);
    const auto ok = parse_acoustid_lookup(lookup_json);
    ASSERT_TRUE(ok.ok());
    EXPECT_EQ(ok.value().size(), 2U);
}

}  // namespace dc::net

/// A setting replaces the application key of the build; an empty setting keeps it.
TEST(AcoustIdKey, SettingReplacesTheKeyOfTheBuild) {
    EXPECT_EQ(dc::net::acoustid_app_key("venue-key"), "venue-key");
    EXPECT_EQ(dc::net::acoustid_app_key(""), std::string(dc::net::program_acoustid_key()));
}

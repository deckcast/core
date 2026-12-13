// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "fake_http.hpp"

#include <deckcast/net/http.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace dc::net {
namespace {

using namespace std::chrono_literals;
using test::FakeHttpClient;

/// A retry policy with short delays, for fast tests.
RetryPolicy fast_retry(int attempts) {
    RetryPolicy policy;
    policy.max_attempts = attempts;
    policy.first_delay = 1ms;
    policy.max_delay = 50ms;
    return policy;
}

/// Unreserved characters stay; other bytes become %XX.
TEST(UrlEncode, KeepsUnreservedCharactersAndEncodesOthers) {
    EXPECT_EQ(url_encode("AZaz09-._~"), "AZaz09-._~");
    EXPECT_EQ(url_encode("a b&c=d/e+f"), "a%20b%26c%3Dd%2Fe%2Bf");
    EXPECT_EQ(url_encode("\xC3\xA9"), "%C3%A9");  // é in UTF-8
    EXPECT_EQ(url_encode(""), "");
}

/// A query string starts with "?" and joins encoded fields with "&".
TEST(QueryString, JoinsEncodedFields) {
    EXPECT_EQ(query_string({}), "");
    EXPECT_EQ(query_string({{"a", "1"}, {"b c", "x&y"}}), "?a=1&b%20c=x%26y");
}

/// header() ignores case and gives the first header with the name.
TEST(HttpResponse, FindsHeadersWithoutCase) {
    HttpResponse response;
    response.headers = {{"Content-Type", "text/plain"}, {"X-Two", "1"}, {"x-two", "2"}};
    EXPECT_EQ(response.header("content-type"), "text/plain");
    EXPECT_EQ(response.header("X-TWO"), "1");
    EXPECT_EQ(response.header("Missing"), "");
}

/// Three requests take at least two intervals.
TEST(RateLimiter, SpacesRequestsByTheInterval) {
    RateLimiter limiter(30ms);
    const auto start = std::chrono::steady_clock::now();
    limiter.wait();
    limiter.wait();
    limiter.wait();
    EXPECT_GE(std::chrono::steady_clock::now() - start, 60ms);
}

/// hold_for() delays the next request.
TEST(RateLimiter, HoldDelaysTheNextRequest) {
    RateLimiter limiter(0ms);
    const auto start = std::chrono::steady_clock::now();
    limiter.hold_for(40ms);
    limiter.wait();
    EXPECT_GE(std::chrono::steady_clock::now() - start, 40ms);
}

/// A good first response needs no retry.
TEST(SendWithRetry, GivesTheFirstGoodResponse) {
    FakeHttpClient client;
    client.add(200, "ok");
    RateLimiter limiter(0ms);
    HttpRequest request;
    request.url = "https://example.test/a";
    const auto response = send_with_retry(client, request, limiter, fast_retry(3));
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().body, "ok");
    EXPECT_EQ(client.requests.size(), 1U);
}

/// Status 503 and a failed send are tried again.
TEST(SendWithRetry, RetriesBusyStatusesAndFailures) {
    FakeHttpClient client;
    client.add(503, "busy");
    client.add_failure();
    client.add(200, "ok");
    RateLimiter limiter(0ms);
    HttpRequest request;
    request.url = "https://example.test/a";
    const auto response = send_with_retry(client, request, limiter, fast_retry(3));
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().body, "ok");
    EXPECT_EQ(client.requests.size(), 3U);
}

/// After the last attempt, the last response is the result.
TEST(SendWithRetry, StopsAfterTheLastAttempt) {
    FakeHttpClient client;
    client.add(429, "slow down");
    client.add(429, "slow down");
    client.add(200, "too late");
    RateLimiter limiter(0ms);
    const auto response = send_with_retry(client, HttpRequest{}, limiter, fast_retry(2));
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().status, 429);
    EXPECT_EQ(client.requests.size(), 2U);
}

/// Status 404 is not tried again.
TEST(SendWithRetry, DoesNotRetryClientErrors) {
    FakeHttpClient client;
    client.add(404, "");
    RateLimiter limiter(0ms);
    const auto response = send_with_retry(client, HttpRequest{}, limiter, fast_retry(3));
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().status, 404);
    EXPECT_EQ(client.requests.size(), 1U);
}

/// Retry-After sets the delay, limited to max_delay.
TEST(SendWithRetry, ObeysRetryAfterUpToTheMaximumDelay) {
    FakeHttpClient client;
    client.add(503, "", {{"Retry-After", "100"}});  // 100 s, limited to max_delay (50 ms).
    client.add(200, "ok");
    RateLimiter limiter(0ms);
    const auto start = std::chrono::steady_clock::now();
    const auto response = send_with_retry(client, HttpRequest{}, limiter, fast_retry(2));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    ASSERT_TRUE(response.ok());
    EXPECT_EQ(response.value().body, "ok");
    EXPECT_GE(elapsed, 45ms);
    EXPECT_LT(elapsed, 5s);
}

/// When every attempt fails, the failure is the result.
TEST(SendWithRetry, GivesTheFailureWhenEveryAttemptFails) {
    FakeHttpClient client;
    client.add_failure();
    client.add_failure();
    RateLimiter limiter(0ms);
    const auto response = send_with_retry(client, HttpRequest{}, limiter, fast_retry(2));
    ASSERT_FALSE(response.ok());
    EXPECT_EQ(response.error().code, ErrorCode::io);
}

}  // namespace
}  // namespace dc::net

/// The download of the base class writes the body of send() to the file, and an error status gives
/// no file.
TEST(HttpClientDownload, WritesTheBodyOfSend) {
    dc::net::test::FakeHttpClient client;
    client.add(200, "body");
    client.add(500, "error");
    const auto dir = std::filesystem::temp_directory_path() / "dc_net_fake_download";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    dc::net::HttpRequest request;
    request.url = "https://example.org/file";
    const auto ok = client.download(request, dir / "f.txt");
    ASSERT_TRUE(ok.ok()) << ok.error().message;
    EXPECT_EQ(ok.value().bytes, 4U);
    std::ifstream in(dir / "f.txt", std::ios::binary);
    EXPECT_EQ(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), "body");
    in.close();
    const auto bad = client.download(request, dir / "g.txt");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, dc::ErrorCode::io);
    EXPECT_FALSE(std::filesystem::exists(dir / "g.txt"));
    std::filesystem::remove_all(dir);
}

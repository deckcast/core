// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/object/crypto.hpp>
#include <deckcast/object/sigv4.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <string>

namespace dc::object {
namespace {

using namespace std::chrono;

/// The example keys of the documentation of the S3 API.
Credentials example_keys() {
    return {"AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY", ""};
}

/// The time of the examples: 24 May 2013, 00:00:00 UTC.
system_clock::time_point example_time() {
    return sys_days{year{2013} / May / 24};
}

/// Gives the value of a header of a request, or an empty string.
std::string header_of(const net::HttpRequest& request, std::string_view name) {
    for (const auto& [n, v] : request.headers) {
        if (n == name) {
            return v;
        }
    }
    return {};
}

/// The examples of the documentation of the S3 API: a GET with a range, a PUT with a storage class,
/// a list with a query, and a query with an empty value. The signatures must be the same.
TEST(SigV4, S3Examples) {
    net::HttpRequest get;
    get.url = "https://examplebucket.s3.amazonaws.com/test.txt";
    get.headers.emplace_back("Range", "bytes=0-9");
    ASSERT_TRUE(sign_request(get, example_keys(), "us-east-1", empty_payload_sha256, example_time()).ok());
    EXPECT_EQ(header_of(get, "Authorization"),
              "AWS4-HMAC-SHA256 Credential=AKIAIOSFODNN7EXAMPLE/20130524/us-east-1/s3/aws4_request, "
              "SignedHeaders=host;range;x-amz-content-sha256;x-amz-date, "
              "Signature=f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41");
    EXPECT_EQ(header_of(get, "Host"), "examplebucket.s3.amazonaws.com");
    EXPECT_EQ(header_of(get, "x-amz-date"), "20130524T000000Z");

    net::HttpRequest put;
    put.method = "PUT";
    put.url = "https://examplebucket.s3.amazonaws.com/" + encode_path("test$file.text");
    put.body = "Welcome to Amazon S3.";
    put.headers.emplace_back("Date", "Fri, 24 May 2013 00:00:00 GMT");
    put.headers.emplace_back("x-amz-storage-class", "REDUCED_REDUNDANCY");
    ASSERT_TRUE(sign_request(put, example_keys(), "us-east-1", to_hex(sha256(put.body)), example_time()).ok());
    EXPECT_NE(header_of(put, "Authorization")
                  .find("SignedHeaders=date;host;x-amz-content-sha256;x-amz-date;x-amz-storage-class, "
                        "Signature=98ad721746da40c64f1a55b78f14c238d841ea1380cd77a1b5971af0ece108bd"),
              std::string::npos);

    net::HttpRequest list;
    list.url = "https://examplebucket.s3.amazonaws.com/?prefix=J&max-keys=2";
    ASSERT_TRUE(sign_request(list, example_keys(), "us-east-1", empty_payload_sha256, example_time()).ok());
    EXPECT_NE(header_of(list, "Authorization")
                  .find("Signature=34b48302e7b5fa45bde8084f4b7868a86f0a534bc59db6670ed5711ef69dc6f7"),
              std::string::npos);

    net::HttpRequest lifecycle;
    lifecycle.url = "https://examplebucket.s3.amazonaws.com/?lifecycle";
    ASSERT_TRUE(sign_request(lifecycle, example_keys(), "us-east-1", empty_payload_sha256, example_time()).ok());
    EXPECT_NE(header_of(lifecycle, "Authorization")
                  .find("Signature=fea454ca298b7da1c68078a5d1bdbfbbe0d65c699e0f91ac7a200a0136783543"),
              std::string::npos);

    // A second signature replaces the headers of the first one.
    ASSERT_TRUE(sign_request(get, example_keys(), "us-east-1", empty_payload_sha256, example_time()).ok());
    int count = 0;
    for (const auto& field : get.headers) {
        count += field.first == "Authorization" ? 1 : 0;
    }
    EXPECT_EQ(count, 1);
    EXPECT_NE(header_of(get, "Authorization").find("f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41"),
              std::string::npos);
}

/// The presigned URL of the example of the documentation of the S3 API is the same.
TEST(SigV4, PresignExample) {
    auto url = presign_url("GET", "https://examplebucket.s3.amazonaws.com/test.txt", example_keys(), "us-east-1",
                           seconds{86400}, example_time());
    ASSERT_TRUE(url.ok()) << url.error().message;
    EXPECT_EQ(url.value(),
              "https://examplebucket.s3.amazonaws.com/test.txt?X-Amz-Algorithm=AWS4-HMAC-SHA256"
              "&X-Amz-Credential=AKIAIOSFODNN7EXAMPLE%2F20130524%2Fus-east-1%2Fs3%2Faws4_request"
              "&X-Amz-Date=20130524T000000Z&X-Amz-Expires=86400&X-Amz-SignedHeaders=host"
              "&X-Amz-Signature=aeeed9bbccd4d02ee5c0109b86d86835f995330da4c265957d157751f604d404");
    EXPECT_FALSE(presign_url("GET", "https://a/b", example_keys(), "us-east-1", seconds{0}, example_time()).ok());
    EXPECT_FALSE(
        presign_url("GET", "https://a/b", example_keys(), "us-east-1", seconds{8 * 86400}, example_time()).ok());
    EXPECT_FALSE(presign_url("GET", "https://a/b", Credentials{}, "us-east-1", seconds{60}, example_time()).ok());
}

/// A temporary key adds the x-amz-security-token header, and the header is signed.
TEST(SigV4, SessionToken) {
    auto keys = example_keys();
    keys.session_token = "token/with+chars";
    net::HttpRequest get;
    get.url = "https://examplebucket.s3.amazonaws.com/test.txt";
    ASSERT_TRUE(sign_request(get, keys, "us-east-1", empty_payload_sha256, example_time()).ok());
    EXPECT_EQ(header_of(get, "x-amz-security-token"), "token/with+chars");
    EXPECT_NE(header_of(get, "Authorization").find("x-amz-security-token"), std::string::npos);
    auto url = presign_url("GET", get.url, keys, "us-east-1", seconds{60}, example_time());
    ASSERT_TRUE(url.ok());
    EXPECT_NE(url.value().find("X-Amz-Security-Token=token%2Fwith%2Bchars"), std::string::npos);
}

/// The URL parts, the path encoding, the time and the canonical query.
TEST(SigV4, Helpers) {
    auto parts = split_url("HTTPS://Minio.Example.net:9000/bucket/a%20b?x=1&y");
    ASSERT_TRUE(parts.ok());
    EXPECT_EQ(parts.value().scheme, "https");
    EXPECT_EQ(parts.value().host, "minio.example.net:9000");
    EXPECT_EQ(parts.value().path, "/bucket/a%20b");
    EXPECT_EQ(parts.value().query, "x=1&y");
    parts = split_url("https://s3.amazonaws.com:443");
    ASSERT_TRUE(parts.ok());
    EXPECT_EQ(parts.value().host, "s3.amazonaws.com");
    EXPECT_EQ(parts.value().path, "/");
    parts = split_url("http://[::1]:9000/b");
    ASSERT_TRUE(parts.ok());
    EXPECT_EQ(parts.value().host, "[::1]:9000");
    EXPECT_FALSE(split_url("ftp://a/b").ok());
    EXPECT_FALSE(split_url("https://user:pw@a/b").ok());
    EXPECT_FALSE(split_url("a/b").ok());
    EXPECT_FALSE(split_url("https:///b").ok());

    EXPECT_EQ(encode_path("music/Ä b+c~_-.mp3"), "music/%C3%84%20b%2Bc~_-.mp3");
    EXPECT_EQ(amz_date(sys_days{year{2026} / December / 9} + hours{23} + minutes{5} + seconds{7} + milliseconds{900}),
              "20261209T230507Z");
    EXPECT_EQ(canonical_query("prefix=J&max-keys=2&uploads&b=2&b=1"), "b=1&b=2&max-keys=2&prefix=J&uploads=");
    EXPECT_EQ(canonical_query(""), "");
}

}  // namespace
}  // namespace dc::object

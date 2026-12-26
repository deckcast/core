// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/server/http.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <string_view>

namespace dc::server {
namespace {

/// The % codes change to bytes. An incorrect code and a zero byte give no value.
TEST(Http, DecodesPercent) {
    EXPECT_EQ(decode_percent("a%20b+c%2Fd%c3%A9"), "a b+c/d\xc3\xa9");
    EXPECT_EQ(decode_percent(""), "");
    for (const char* text : {"%", "%2", "a%", "%zz", "%-1", "%00", "%0x"}) {
        EXPECT_FALSE(decode_percent(text)) << text;
    }
}

/// The query keeps its order, and a value with no "=" or an incorrect code does not stop the others.
TEST(Http, ReadsTheQuery) {
    HttpRequest request;
    request.query = "q=two+words&&tag=a%26b&tag=c&flag&bad=%zz&x=1=2";
    const net::Fields expected{{"q", "two words"}, {"tag", "a&b"}, {"tag", "c"},
                               {"flag", ""},       {"bad", "%zz"}, {"x", "1=2"}};
    EXPECT_EQ(request.query_values(), expected);
}

/// An ID is a whole number larger than 0.
TEST(Http, ReadsAnId) {
    HttpRequest request;
    const auto id = [&request](const char* text) {
        request.params = {{"id", text}};
        return request.id("id");
    };
    EXPECT_EQ(id("42").value(), 42);
    for (const char* text : {"", "0", "-1", "1x", " 1", "9223372036854775808"}) {
        EXPECT_EQ(id(text).error().code, ErrorCode::invalid_argument) << text;
    }
    EXPECT_FALSE(request.id("other").ok());
}

/// The date has the form of RFC 9110.
TEST(Http, Date) {
    EXPECT_EQ(http_date(784111777), "Sun, 06 Nov 1994 08:49:37 GMT");
    EXPECT_EQ(http_date(0), "Thu, 01 Jan 1970 00:00:00 GMT");
}

/// The replies have the form that the clients read.
TEST(Http, MakesReplies) {
    const HttpReply error = HttpReply::error(fail(ErrorCode::not_found, "No asset."));
    EXPECT_EQ(error.status, 404);
    EXPECT_EQ(error.body, R"({"code":"not_found","message":"No asset."})");
    EXPECT_EQ(HttpReply::empty().status, 204);
    EXPECT_EQ(HttpReply::json("[]", 201).status, 201);
}

/// The header "Range" selects a part of the file. A mistake in it gives the whole file.
TEST(Http, SendsAPartOfAFile) {
    const auto file = std::filesystem::temp_directory_path() / "dc_http_part.bin";
    ASSERT_TRUE(write_file_atomic(file, std::string_view("0123456789")).ok());
    HttpRequest request;
    const HttpReply whole = HttpReply::of_file(request, file);
    EXPECT_EQ(whole.status, 200);
    EXPECT_EQ(whole.file->length, 0U);
    request.headers = {{"range", "bytes=4-"}};
    const HttpReply part = HttpReply::of_file(request, file);
    EXPECT_EQ(part.status, 206);
    EXPECT_EQ(part.file->offset, 4U);
    EXPECT_EQ(part.file->length, 6U);
    EXPECT_EQ(part.headers.back().second, "bytes 4-9/10");
    request.headers = {{"range", "bytes=10-"}};
    EXPECT_EQ(HttpReply::of_file(request, file).status, 416);
    request.headers = {{"range", "bytes=x"}};
    EXPECT_EQ(HttpReply::of_file(request, file).status, 200);
    std::filesystem::remove(file);
    EXPECT_EQ(HttpReply::of_file(request, file).status, 404);
}

}  // namespace
}  // namespace dc::server

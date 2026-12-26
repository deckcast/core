// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/api_error.hpp>

#include <gtest/gtest.h>

namespace dc::client {
namespace {

/// Each code of core goes through the JSON form and comes back.
TEST(ApiError, RoundTrip) {
    for (const ErrorCode code : {ErrorCode::invalid_argument, ErrorCode::not_found, ErrorCode::io, ErrorCode::parse,
                                 ErrorCode::unsupported, ErrorCode::conflict, ErrorCode::internal}) {
        const Error error = read_error(http_status(code), error_body(api_code(code), "It \"failed\"."));
        EXPECT_EQ(error.code, code);
        EXPECT_EQ(error.message, "It \"failed\".");
    }
    EXPECT_EQ(error_body("not_found", "No."), R"({"code":"not_found","message":"No."})");
}

/// A code that core does not have, and a body in a different form, give the code of the status.
TEST(ApiError, OtherBodies) {
    const Error refused = read_error(403, R"({"code": "forbidden", "message": "Not for you."})");
    EXPECT_EQ(refused.code, ErrorCode::unsupported);
    EXPECT_EQ(refused.message, "Not for you.");
    for (const char* body : {"", "<html>Bad gateway</html>", "[1]", R"({"message": 5})"}) {
        const Error error = read_error(502, body);
        EXPECT_EQ(error.code, ErrorCode::io) << body;
        EXPECT_EQ(error.message, "The server answered with status 502.") << body;
    }
    EXPECT_EQ(read_error(404, "").code, ErrorCode::not_found);
    EXPECT_EQ(read_error(503, "").code, ErrorCode::conflict);
}

/// A message with bytes that are not UTF-8 does not throw.
TEST(ApiError, BadUtf8) {
    EXPECT_FALSE(error_body("io", "bad \xff name").empty());
}

}  // namespace
}  // namespace dc::client

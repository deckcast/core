// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/disc_jobs/cover_art.hpp>
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

/// An HTTP client that gives one prepared response.
class FakeHttp final : public net::HttpClient {
public:
    /// Gives the prepared response and keeps the URL.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        url = request.url;
        return response;
    }
    net::HttpResponse response;
    std::string url;
};

/// Gives the first bytes of a JPEG file and some data.
std::string jpeg_bytes() {
    return std::string("\xFF\xD8\xFF\xE0", 4) + "JFIF data";
}

/// Gives bytes as std::byte.
std::vector<std::byte> as_bytes(const std::string& text) {
    const auto* p = reinterpret_cast<const std::byte*>(text.data());
    return {p, p + text.size()};
}

/// Checks the image type from the signature.
TEST(CoverArt, FindsTheImageType) {
    EXPECT_EQ(image_mime_type(as_bytes(jpeg_bytes())), "image/jpeg");
    EXPECT_EQ(image_mime_type(as_bytes(std::string("\x89PNG\r\n\x1A\n", 8) + "IHDR")), "image/png");
    EXPECT_EQ(image_mime_type(as_bytes("GIF89a")), "");
    EXPECT_EQ(image_mime_type({}), "");
}

/// Checks a cover, a release with no cover, an empty release ID, a server error and data that is not an image.
TEST(CoverArt, Fetch) {
    FakeHttp http;
    http.response.status = 200;
    http.response.body = jpeg_bytes();
    auto found = fetch_cover_art(http, "abc-123");
    ASSERT_TRUE(found.ok());
    ASSERT_TRUE(found.value().has_value());
    EXPECT_EQ(found.value()->mime_type, "image/jpeg");
    EXPECT_EQ(found.value()->data.size(), jpeg_bytes().size());
    EXPECT_EQ(http.url, "https://coverartarchive.org/release/abc-123/front-500");
    http.response.status = 404;
    auto missing = fetch_cover_art(http, "abc-123");
    ASSERT_TRUE(missing.ok());
    EXPECT_FALSE(missing.value().has_value());
    http.url.clear();
    EXPECT_FALSE(fetch_cover_art(http, "").value().has_value());
    EXPECT_TRUE(http.url.empty());
    http.response.status = 503;
    EXPECT_EQ(fetch_cover_art(http, "abc-123").error().code, ErrorCode::io);
    http.response.status = 200;
    http.response.body = "<html>";
    EXPECT_EQ(fetch_cover_art(http, "abc-123").error().code, ErrorCode::unsupported);
}

/// Checks the cover file: its name, a file that exists, and overwrite.
TEST(CoverArt, WritesTheCoverFile) {
    test::TestDir dir;
    CoverArt cover{"image/png", as_bytes("png data")};
    auto file = write_cover_file(dir.path() / "Album", cover, false);
    ASSERT_TRUE(file.ok());
    EXPECT_EQ(file.value().filename(), "cover.png");
    EXPECT_EQ(test::read_file(file.value()).size(), 8U);
    CoverArt other{"image/png", as_bytes("other")};
    ASSERT_TRUE(write_cover_file(dir.path() / "Album", other, false).ok());
    EXPECT_EQ(test::read_file(file.value()).size(), 8U);
    ASSERT_TRUE(write_cover_file(dir.path() / "Album", other, true).ok());
    EXPECT_EQ(test::read_file(file.value()).size(), 5U);
    EXPECT_EQ(embed_cover(dir.path() / "x.wav", cover).error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::disc_jobs

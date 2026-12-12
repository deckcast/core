// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "assets_test_util.hpp"

using dc::usize;

namespace {

using dc::ErrorCode;
using dc::assets::Blake3;
using dc::assets::hash_file;
using dc::assets::HashOptions;
using dc::assets::is_blake3_text;
using dc::assets::test::TempFolder;

/// Gives the input of the official BLAKE3 test vectors: byte i is i mod 251.
std::vector<std::byte> vector_input(usize size) {
    std::vector<std::byte> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<std::byte>(i % 251);
    }
    return out;
}

/// The official test vectors of BLAKE3, with the default 32-byte output.
TEST(Blake3, TestVectors) {
    const std::pair<usize, const char*> cases[] = {
        {0, "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262"},
        {1, "2d3adedff11b61f14c886e35afa036736dcd87a74d27b5c1510225d0f592e213"},
        {1023, "10108970eeda3eb932baac1428c7a2163b0e924c9a9e25b35bba72b28f70bd11"},
        {1024, "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7"},
        {1025, "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444"},
        {8192, "aae792484c8efe4f19e2ca7d371d8c467ffb10748d8a5a1ae579948f718a2a63"},
        {102400, "bc3e3d41a1146b069abffad3c0d44860cf664390afce4d9661f7902e7943e085"},
    };
    for (const auto& [size, hex] : cases) {
        Blake3 hash;
        hash.update(vector_input(size));
        EXPECT_EQ(hash.text(), std::string("blake3:") + hex) << size;
    }
}

/// Data in parts gives the same result as data in one part, and reset() starts again.
TEST(Blake3, Parts) {
    const auto data = vector_input(100000);
    Blake3 whole;
    whole.update(data);
    Blake3 parts;
    for (usize i = 0; i < data.size(); i += 777) {
        parts.update(std::span(data).subspan(i, std::min<usize>(777, data.size() - i)));
    }
    EXPECT_EQ(parts.text(), whole.text());
    EXPECT_EQ(parts.digest(), whole.digest());
    parts.reset();
    EXPECT_EQ(parts.text(), "blake3:af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");

    Blake3 moved = std::move(whole);
    Blake3 abc;
    abc.update(std::string_view("abc"));
    moved = std::move(abc);
    EXPECT_EQ(moved.text(), "blake3:6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");
}

/// hash_file() reads the whole file in parts, and gives errors for a missing file and a cancel.
TEST(Blake3, HashFile) {
    TempFolder folder;
    const auto data = vector_input(102400);
    const auto file = folder.path() / "data.bin";
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    HashOptions small;
    small.buffer_bytes = 5000;
    auto hash = hash_file(file, small);
    ASSERT_TRUE(hash.ok()) << hash.error().message;
    EXPECT_EQ(hash.value(), "blake3:bc3e3d41a1146b069abffad3c0d44860cf664390afce4d9661f7902e7943e085");
    EXPECT_TRUE(is_blake3_text(hash.value()));

    auto missing = hash_file(folder.path() / "none.bin");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);

    std::atomic<bool> cancel{true};
    HashOptions cancelled;
    cancelled.cancel = &cancel;
    auto stopped = hash_file(file, cancelled);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

/// is_blake3_text() needs the prefix and 64 lower-case hex digits.
TEST(Blake3, Text) {
    const std::string good = "blake3:" + std::string(64, 'a');
    EXPECT_TRUE(is_blake3_text(good));
    EXPECT_FALSE(is_blake3_text("blake3:" + std::string(63, 'a')));
    EXPECT_FALSE(is_blake3_text("blake3:" + std::string(64, 'A')));
    EXPECT_FALSE(is_blake3_text("sha256:" + std::string(64, 'a')));
    EXPECT_FALSE(is_blake3_text(""));
}

}  // namespace

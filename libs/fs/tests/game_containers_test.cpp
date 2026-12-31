// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The tests of the image containers of Nintendo discs. The writers here make small files from the format note. CI also
// checks the readers with files of wit; see tools/game_disc_check.py.

#include "../src/codecs.hpp"
#include "../src/wia.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

using endian::put_be16;
using endian::put_be32;
using endian::put_be64;
using endian::put_le32;
using endian::put_le64;

/// A test with its own folder.
class GameContainer : public ::testing::Test {
protected:
    /// Makes the folder, with the name of the test.
    void SetUp() override {
        folder_ = std::filesystem::temp_directory_path() /
                  (std::string("dc_game_container_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(folder_);
        std::filesystem::create_directories(folder_);
    }
    /// Removes the folder.
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(folder_, ignored);
    }
    /// Writes a file and gives its path.
    std::filesystem::path write(const std::string& name, const std::vector<u8>& bytes) const {
        const auto path = folder_ / name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return path;
    }

private:
    std::filesystem::path folder_;
};

/// Gives random bytes.
std::vector<u8> random_bytes(usize count, u32 seed) {
    std::mt19937 random(seed);
    std::vector<u8> out(count);
    std::generate(out.begin(), out.end(), [&random] { return static_cast<u8>(random()); });
    return out;
}

/// Adds bytes to the end of a vector.
void append(std::vector<u8>& out, const std::vector<u8>& bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/// Reads the image of a container and compares it with the expected bytes, also with a read that starts in a block.
void expect_image(const std::filesystem::path& file, PackedFormat format, const std::vector<u8>& want) {
    EXPECT_EQ(detect_packed_format(file), format);
    auto source = open_packed_source(file);
    ASSERT_TRUE(source.ok()) << source.error().message;
    ASSERT_NE(packed_info(*source.value()), nullptr);
    EXPECT_EQ(packed_info(*source.value())->size, want.size());
    std::vector<u8> got(want.size());
    ASSERT_TRUE(source.value()->read_bytes(0, got).ok());
    EXPECT_TRUE(got == want);
    std::vector<u8> part(5000);
    ASSERT_TRUE(source.value()->read_bytes(want.size() / 2 - 777, part).ok());
    EXPECT_TRUE(
        std::equal(part.begin(), part.end(), want.begin() + static_cast<std::ptrdiff_t>(want.size() / 2 - 777)));
    EXPECT_NE(detect_image_format(file), ImageFormat::unknown);
}

/// A GCZ file has compressed blocks and plain blocks.
TEST_F(GameContainer, ReadsGcz) {
    if (!detail::have_zlib()) {
        GTEST_SKIP() << "This build has no zlib";
    }
    constexpr u32 kBlock = 0x4000;
    std::vector<u8> image(kBlock, 0x42);
    append(image, random_bytes(kBlock, 1));
    append(image, std::vector<u8>(kBlock, 0x17));
    std::vector<u8> table(3 * 12);
    std::vector<u8> data;
    for (usize i = 0; i < 3; ++i) {
        const std::span<const u8> block(&image[i * kBlock], kBlock);
        if (i == 1) {
            put_le64(&table[i * 8], data.size() | (u64{1} << 63U));
            data.insert(data.end(), block.begin(), block.end());
        } else {
            put_le64(&table[i * 8], data.size());
            append(data, detail::deflate_block(block, detail::DeflateWrap::zlib, 9).value());
        }
    }
    std::vector<u8> file(32);
    put_le32(&file[0], 0xB10BC001);
    put_le64(&file[8], data.size());
    put_le64(&file[16], image.size());
    put_le32(&file[24], kBlock);
    put_le32(&file[28], 3);
    append(file, table);
    append(file, data);
    expect_image(write("game.gcz", file), PackedFormat::gcz, image);
}

/// A Nintendo CISO file has the magic of the PSP format, but a map of blocks.
TEST_F(GameContainer, ReadsNintendoCiso) {
    constexpr usize kBlock = 0x8000;
    const auto first = random_bytes(kBlock, 2);
    const auto last = random_bytes(kBlock, 3);
    std::vector<u8> file(0x8000);
    std::memcpy(file.data(), "CISO", 4);
    put_le32(&file[4], kBlock);
    file[8] = 1;
    file[8 + 2] = 1;
    append(file, first);
    append(file, last);
    std::vector<u8> image = first;
    image.resize(2 * kBlock);
    append(image, last);
    expect_image(write("game.ciso", file), PackedFormat::nintendo_ciso, image);
}

/// A WBFS file can be in two parts, and its blocks can be in any order.
TEST_F(GameContainer, ReadsWbfsInParts) {
    constexpr usize kBlock = 0x8000;
    const auto a = random_bytes(kBlock, 4);
    const auto b = random_bytes(kBlock, 5);
    // The block table has 286864 entries, so the facts of the disc need 18 blocks of 32 KiB.
    constexpr usize kDataBlock = 20;
    std::vector<u8> file(kDataBlock * kBlock);
    std::memcpy(file.data(), "WBFS", 4);
    file[8] = 9;
    file[9] = 15;
    file[12] = 1;
    put_be16(&file[512 + 0x100], kDataBlock + 1);
    put_be16(&file[512 + 0x100 + 4], kDataBlock);
    append(file, b);
    const auto path = write("game.wbfs", file);
    write("game.wbf1", a);
    std::vector<u8> image = a;
    image.resize(2 * kBlock);
    append(image, b);
    expect_image(path, PackedFormat::wbfs, image);
}

/// A WUX file has each different sector one time.
TEST_F(GameContainer, ReadsWux) {
    constexpr usize kBlock = 0x8000;
    const auto a = random_bytes(kBlock, 6);
    const auto b = random_bytes(kBlock, 7);
    std::vector<u8> file(kBlock);
    std::memcpy(file.data(), "WUX0", 4);
    put_le32(&file[4], 0x1099D02E);
    put_le32(&file[8], kBlock);
    put_le64(&file[16], 4 * kBlock);
    const std::array<u32, 4> order{0, 1, 0, 1};
    std::vector<u8> image;
    for (usize i = 0; i < order.size(); ++i) {
        put_le32(&file[32 + i * 4], order[i]);
        append(image, order[i] == 0 ? a : b);
    }
    append(file, a);
    append(file, b);
    expect_image(write("game.wux", file), PackedFormat::wux, image);
}

/// The generator gives the same bytes in one read and in parts, and skip() agrees with fill(). The expected bytes come
/// from a separate implementation of the description, in Python.
TEST_F(GameContainer, MakesThePaddingOfRvz) {
    std::array<u8, detail::PaddingGenerator::kSeedBytes> seed{};
    for (usize i = 0; i < seed.size(); ++i) {
        seed[i] = static_cast<u8>(i * 7 + 1);
    }
    std::vector<u8> all(10000);
    detail::PaddingGenerator(seed).fill(all);
    const std::array<u8, 16> expected{0x18, 0x36, 0x75, 0x16, 0x20, 0x0F, 0x15, 0xE2,
                                      0xD1, 0x7C, 0x4F, 0x0F, 0x3D, 0x77, 0x5B, 0x10};
    const std::array<u8, 16> later{0x31, 0x4C, 0xCF, 0xDE, 0x8D, 0x50, 0x4A, 0xEC,
                                   0x4C, 0x1F, 0xA8, 0x35, 0xB0, 0x22, 0xB8, 0xC8};
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), all.begin()));
    EXPECT_TRUE(std::equal(later.begin(), later.end(), all.begin() + 5000));
    detail::PaddingGenerator parts(seed);
    parts.skip(4999);
    std::vector<u8> tail(5001);
    parts.fill(std::span<u8>(tail).first(3));
    parts.fill(std::span<u8>(tail).subspan(3));
    EXPECT_TRUE(std::equal(tail.begin(), tail.end(), all.begin() + 4999));
}

/// Makes an RVZ file without compression. The first chunk is packed (stored bytes and then padding), the second chunk
/// is zeros, and the third chunk is plain. image gets the contents of the disc.
std::vector<u8> make_rvz(std::vector<u8>& image, bool partition) {
    constexpr usize kChunk = 0x8000;
    const auto stored = random_bytes(1000, 8);
    const auto plain = random_bytes(kChunk, 9);
    std::array<u8, detail::PaddingGenerator::kSeedBytes> seed{};
    seed.fill(0x5B);
    std::vector<u8> packed(4);
    put_be32(packed.data(), static_cast<u32>(stored.size()));
    append(packed, stored);
    packed.resize(packed.size() + 4);
    put_be32(&packed[packed.size() - 4], 0x80000000U | static_cast<u32>(kChunk - stored.size()));
    packed.insert(packed.end(), seed.begin(), seed.end());

    image = stored;
    image.resize(kChunk);
    detail::PaddingGenerator padding(seed);
    padding.skip(stored.size());
    padding.fill(std::span<u8>(image).subspan(stored.size()));
    image.resize(2 * kChunk);
    append(image, plain);

    constexpr usize kDisc = 0x48;
    std::vector<u8> file(0x400);
    /// Adds bytes at a multiple of 4 and gives their place.
    const auto add = [&file](const std::vector<u8>& bytes) {
        file.resize((file.size() + 3) / 4 * 4);
        const usize at = file.size();
        append(file, bytes);
        return static_cast<u32>(at);
    };
    std::vector<u8> groups(3 * 12);
    put_be32(&groups[0], add(packed) / 4);
    put_be32(&groups[4], static_cast<u32>(packed.size()));
    put_be32(&groups[8], static_cast<u32>(packed.size()));
    put_be32(&groups[24], add(plain) / 4);
    put_be32(&groups[28], static_cast<u32>(plain.size()));
    std::vector<u8> raw(24);
    put_be64(&raw[0], 0x80);
    put_be64(&raw[8], image.size() - 0x80);
    put_be32(&raw[20], 3);
    const u32 raw_at = add(raw);
    const u32 groups_at = add(groups);
    std::memcpy(file.data(), "RVZ\x01", 4);
    put_be64(&file[0x24], image.size());
    put_be32(&file[kDisc + 12], kChunk);
    std::copy_n(image.begin(), 0x80, file.begin() + kDisc + 16);
    put_be32(&file[kDisc + 0xB4], partition ? 0 : 1);
    put_be64(&file[kDisc + 0xB8], raw_at);
    put_be32(&file[kDisc + 0xC0], partition ? 0 : static_cast<u32>(raw.size()));
    put_be32(&file[kDisc + 0xC4], 3);
    put_be64(&file[kDisc + 0xC8], groups_at);
    put_be32(&file[kDisc + 0xD0], static_cast<u32>(groups.size()));
    if (partition) {
        std::vector<u8> part(48);
        put_be32(&part[20], 3);
        put_be32(&part[28], 3);
        put_be32(&file[kDisc + 0x90], 1);
        put_be32(&file[kDisc + 0x94], 48);
        put_be64(&file[kDisc + 0x98], file.size());
        append(file, part);
    }
    return file;
}

/// An RVZ file gives the stored bytes, the padding, the zeros and the plain chunk.
TEST_F(GameContainer, ReadsRvz) {
    std::vector<u8> image;
    const auto file = make_rvz(image, false);
    expect_image(write("game.rvz", file), PackedFormat::rvz, image);
}

/// Damaged files give an error or other bytes, but no crash.
TEST_F(GameContainer, SurvivesDamage) {
    std::vector<u8> image;
    const auto good = make_rvz(image, true);
    std::mt19937 random(10);
    for (int round = 0; round < 300; ++round) {
        auto bad = good;
        for (int n = 0; n < 4; ++n) {
            bad[random() % 0x130] = static_cast<u8>(random());
        }
        std::memcpy(bad.data(), "RVZ\x01", 4);
        auto source = open_packed_source(write("bad.rvz", bad));
        std::vector<u8> part(3000);
        if (source.ok() && source.value()->block_count() > 2) {
            (void)source.value()->read_bytes(0x7000, part);
        }
    }
}

}  // namespace
}  // namespace dc::fs

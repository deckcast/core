// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The tests of the readers of encrypted game discs. The test makes small discs and encrypts them with its own keys,
// which are only for these tests.

#include "encrypted_disc_images.hpp"

#include <deckcast/base/crypto.hpp>
#include <deckcast/fs/encrypted_disc.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

using namespace test;
using endian::put_be16;

/// Reads a complete file of a volume.
std::vector<u8> read_file(Volume& volume, std::string_view path) {
    const auto entry = volume.find(path);
    if (!entry.ok()) {
        ADD_FAILURE() << path << ": " << entry.error().message;
        return {};
    }
    std::vector<u8> out(static_cast<usize>(entry.value().size));
    const auto n = volume.read(entry.value(), 0, out);
    EXPECT_TRUE(n.ok()) << (n.ok() ? "" : n.error().message);
    EXPECT_EQ(n.ok() ? n.value() : 0, out.size());
    return out;
}

/// The tests that decrypt.
class EncryptedDisc : public ::testing::Test {
protected:
    /// Skips the tests in a build without the crypto library.
    void SetUp() override {
        if (!disc_decryption_available()) {
            GTEST_SKIP() << "This build has no OpenSSL";
        }
    }
};

/// The forms of a key and of a key file.
TEST(DiscKeys, ReadsHexadecimalAndBinaryKeys) {
    const auto key = parse_disc_key(" 0x000102030405060708090a0B0C0D0E0F ");
    ASSERT_TRUE(key);
    EXPECT_EQ((*key)[11], 11);
    EXPECT_FALSE(parse_disc_key("00"));
    EXPECT_FALSE(parse_disc_key("000102030405060708090a0B0C0D0E0G"));

    const auto file = std::filesystem::temp_directory_path() / "dc_disc_keys_test.txt";
    /// Writes the file and reads its keys.
    const auto keys_of = [&file](const std::string& text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        return read_disc_keys(file);
    };
    const auto text = keys_of("# My keys\nfirst = 11111111111111111111111111111111\r\n\n" + std::string(32, '2'));
    ASSERT_TRUE(text.ok());
    ASSERT_EQ(text.value().size(), 2U);
    EXPECT_EQ(text.value()[0], test_key(0x11));
    EXPECT_EQ(text.value()[1], test_key(0x22));
    const auto binary = keys_of(std::string(16, '\x33'));
    ASSERT_TRUE(binary.ok());
    EXPECT_EQ(binary.value().front(), test_key(0x33));
    EXPECT_FALSE(keys_of("no key here").ok());
    std::filesystem::remove(file);
    EXPECT_EQ(read_disc_keys(file).error().code, ErrorCode::not_found);
}

/// The common key and the title key open a Wii disc. Another key gives an empty volume that tells of the partition.
TEST_F(EncryptedDisc, OpensAWiiDiscWithTheKeyOfTheUser) {
    const auto title = test_key(0x5A);
    const auto common = test_key(0xC3);
    const std::vector<test::GameFile> files{{"opening.bnr", pattern(3000, 1)}, {"Stage/one.arc", pattern(3000000, 2)}};
    MemorySource source(make_wii_disc(files, title, common), 2048);
    for (const auto& key : {common, title}) {
        const std::vector<DiscKey> keys{test_key(1), key};
        auto disc = open_wii_disc(source, keys);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        EXPECT_EQ(disc.value()->size(), 1U);
        EXPECT_EQ(disc.value()->locked(), 0U);
        EXPECT_TRUE(read_file(*disc.value(), "/DATA/files/Stage/one.arc") == files[1].data);
        EXPECT_TRUE(read_file(*disc.value(), "/data/FILES/opening.bnr") == files[0].data);
        EXPECT_EQ(read_file(*disc.value(), "/DATA/sys/boot.bin").size(), 0x440U);
    }
    const std::vector<DiscKey> wrong{test_key(1)};
    auto locked = open_wii_disc(source, wrong);
    ASSERT_TRUE(locked.ok());
    EXPECT_EQ(locked.value()->size(), 0U);
    EXPECT_EQ(locked.value()->locked(), 1U);
    MemorySource other(std::vector<u8>(0x60000), 2048);
    EXPECT_FALSE(open_wii_disc(other, wrong).ok());
}

/// Makes a Wii U file table with one file in a folder of the root.
std::vector<u8> make_fst(const std::string& name, u32 size, bool hashed) {
    std::vector<u8> fst(0x8000);
    test::put_text(fst, 0, "FST");
    put_be32(&fst[4], 0x20);
    put_be32(&fst[8], 2);
    // Cluster 1 starts at sector 2 of the partition.
    put_be32(&fst[0x40], 2);
    const usize rows = 0x60;
    fst[rows] = 1;
    put_be32(&fst[rows + 8], 3);
    put_be32(&fst[rows + 0x10], 0x01000000);
    put_be32(&fst[rows + 0x18], 3);
    put_be32(&fst[rows + 0x20], 5);
    put_be32(&fst[rows + 0x28], size);
    put_be16(&fst[rows + 0x2C], hashed ? 0x0400 : 0);
    put_be16(&fst[rows + 0x2E], 1);
    test::put_text(fst, rows + 0x30, "code");
    test::put_text(fst, rows + 0x35, name);
    return fst;
}

/// The key of the disc opens the system partition, whose ticket has the key of the game partition.
TEST_F(EncryptedDisc, OpensAWiiUDisc) {
    const auto disc_key = test_key(0x21);
    const auto common = test_key(0x42);
    const auto title = test_key(0x63);
    constexpr usize kSector = 0x8000;
    std::vector<u8> disc(40 * kSector);
    test::put_text(disc, 0, "WUP-P-TEST");
    /// Gives sectors of the disc.
    const auto sectors = [&disc](usize first, usize count) {
        return std::span<u8>(disc).subspan(first * kSector, count * kSector);
    };
    AesIv cluster_iv{};
    cluster_iv[1] = 1;

    // The system partition is at sector 4: the file table is in sector 5 and cluster 1 is in sector 6.
    const auto ticket = make_ticket(title, common);
    auto fst = make_fst("title.tik", static_cast<u32>(ticket.size()), false);
    encrypt(fst, disc_key);
    std::copy(fst.begin(), fst.end(), sectors(5, 1).begin());
    std::copy(ticket.begin(), ticket.end(), sectors(6, 1).begin());
    encrypt(sectors(6, 1), disc_key, cluster_iv);

    // The game partition is at sector 8. Its file has 18 blocks of 64 KiB with hashes.
    const auto data = pattern(3 * 0xFC00 + 1000, 5);
    fst = make_fst("game.rpx", static_cast<u32>(data.size()), true);
    encrypt(fst, title);
    std::copy(fst.begin(), fst.end(), sectors(9, 1).begin());
    std::vector<u8> padded = data;
    padded.resize(4 * 0xFC00);
    for (usize b = 0; b < 4; ++b) {
        const auto block = sectors(10 + b * 2, 2);
        std::copy_n(padded.begin() + static_cast<std::ptrdiff_t>(b * 0xFC00), 0xFC00, block.begin() + 0x400);
        for (usize i = 0; i < 4; ++i) {
            auto hash = sha1({reinterpret_cast<const char*>(&padded[i * 0xFC00]), 0xFC00});
            hash[1] = static_cast<u8>(hash[1] ^ (i == 0 ? 1U : 0U));
            std::copy(hash.begin(), hash.end(), block.begin() + static_cast<std::ptrdiff_t>(i * 20));
        }
        const auto real = sha1({reinterpret_cast<const char*>(&padded[b * 0xFC00]), 0xFC00});
        AesIv iv{};
        std::copy_n(real.begin(), 16, iv.begin());
        encrypt(block.subspan(0x400), title, iv);
        encrypt(block.first(0x400), title, cluster_iv);
    }

    const auto table = sectors(3, 1);
    put_be32(&table[0], 0xCCA6E67B);
    put_be32(&table[0x1C], 2);
    std::copy_n("GMTEST", 6, &table[0x800]);
    put_be32(&table[0x820], 8);
    std::copy_n("SI", 2, &table[0x880]);
    put_be32(&table[0x8A0], 4);
    encrypt(table, disc_key);

    MemorySource source(disc, 2048);
    const std::vector<DiscKey> keys{common, disc_key};
    auto volume = open_wii_u_disc(source, keys);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value()->locked(), 0U);
    EXPECT_TRUE(read_file(*volume.value(), "/SI/code/title.tik") == ticket);
    EXPECT_TRUE(read_file(*volume.value(), "/GMTEST/code/game.rpx") == data);

    // Without the common key, only the system partition opens.
    const std::vector<DiscKey> only_disc{disc_key};
    auto part = open_wii_u_disc(source, only_disc);
    ASSERT_TRUE(part.ok());
    EXPECT_EQ(part.value()->size(), 1U);
    EXPECT_EQ(part.value()->locked(), 1U);

    // A changed byte does not agree with its hash.
    disc[12 * kSector + 0x500] ^= 1U;
    MemorySource bad(disc, 2048);
    auto damaged = open_wii_u_disc(bad, keys);
    ASSERT_TRUE(damaged.ok());
    const auto entry = damaged.value()->find("/GMTEST/code/game.rpx");
    ASSERT_TRUE(entry.ok());
    std::vector<u8> out(100);
    EXPECT_TRUE(damaged.value()->read(entry.value(), 0, out).ok());
    EXPECT_FALSE(damaged.value()->read(entry.value(), 0xFC00, out).ok());
}

/// The key of the disc decrypts the files. Without it, a read of an encrypted file fails.
TEST_F(EncryptedDisc, OpensAPlayStation3Disc) {
    const auto key = test_key(0x77);
    std::vector<u8> program;
    const auto disc = make_ps3_disc(&key, program);
    std::unique_ptr<BlockSource> source = std::make_unique<MemorySource>(disc, 2048);
    const std::vector<DiscKey> keys{test_key(1), key};
    EXPECT_EQ(open_ps3_disc(source, keys), Ps3Disc::decrypted);
    auto volume = open_iso9660(*source);
    ASSERT_TRUE(volume.ok());
    EXPECT_TRUE(read_file(volume.value(), "/PS3_GAME/USRDIR/EBOOT.BIN") == program);

    source = std::make_unique<MemorySource>(disc, 2048);
    EXPECT_EQ(open_ps3_disc(source, {}), Ps3Disc::locked);
    auto locked = open_iso9660(*source);
    ASSERT_TRUE(locked.ok());
    const auto entry = locked.value().find("/PS3_GAME/USRDIR/EBOOT.BIN");
    ASSERT_TRUE(entry.ok());
    std::vector<u8> out(16);
    EXPECT_EQ(locked.value().read(entry.value(), 0, out).error().code, ErrorCode::unsupported);
}

/// An image that is already decrypted opens without a key, and another disc keeps its source.
TEST_F(EncryptedDisc, KeepsPlainPlayStation3Discs) {
    std::vector<u8> program;
    std::unique_ptr<BlockSource> source = std::make_unique<MemorySource>(make_ps3_disc(nullptr, program), 2048);
    EXPECT_EQ(open_ps3_disc(source, {}), Ps3Disc::plain);
    source = std::make_unique<MemorySource>(std::vector<u8>(100000), 2048);
    EXPECT_EQ(open_ps3_disc(source, {}), Ps3Disc::other);
    EXPECT_NE(source, nullptr);
}

/// Discs with random damage give errors, but no crash.
TEST_F(EncryptedDisc, SurvivesDamage) {
    const auto title = test_key(0x5A);
    const auto good = make_wii_disc({{"a.bin", pattern(40000, 1)}}, title, test_key(3));
    const std::vector<DiscKey> keys{title};
    std::mt19937 random(9);
    for (int round = 0; round < 100; ++round) {
        auto bad = good;
        for (int n = 0; n < 6; ++n) {
            bad[0x40000 + random() % 0x40] = static_cast<u8>(random());
            bad[0x50000 + 0x2A0 + random() % 0x30] = static_cast<u8>(random());
        }
        MemorySource source(std::move(bad), 2048);
        (void)open_wii_disc(source, keys);
    }
}

}  // namespace
}  // namespace dc::fs

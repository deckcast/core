// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small encrypted game discs for the tests. The functions encrypt them with keys that are only for these tests.

#include "../src/disc_crypto.hpp"
#include "../src/wii_cluster.hpp"
#include "game_disc_images.hpp"

#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace dc::fs::test {

using detail::AesCbc;
using detail::AesIv;
using endian::put_be32;

/// A key of the tests: 16 bytes with one value.
inline DiscKey test_key(u8 value) {
    DiscKey key{};
    key.fill(value);
    return key;
}

/// Encrypts bytes in place.
inline void encrypt(std::span<u8> bytes, const DiscKey& key, const AesIv& iv = {}) {
    ASSERT_TRUE(AesCbc(key, AesCbc::Mode::encrypt).run(iv, bytes, bytes));
}

/// Gives bytes that are different at each place.
inline std::vector<u8> pattern(usize count, u32 seed) {
    std::mt19937 random(seed);
    std::vector<u8> out(count);
    std::generate(out.begin(), out.end(), [&random] { return static_cast<u8>(random()); });
    return out;
}

/// A ticket whose title key is encrypted with a common key.
inline std::vector<u8> make_ticket(DiscKey title, const DiscKey& common) {
    std::vector<u8> ticket(0x2A4);
    AesIv iv{};
    for (usize i = 0; i < 8; ++i) {
        ticket[0x1DC + i] = iv[i] = static_cast<u8>(i + 1);
    }
    encrypt(title, common, iv);
    std::copy(title.begin(), title.end(), ticket.begin() + 0x1BF);
    return ticket;
}

/// Makes a Wii disc with one game partition.
inline std::vector<u8> make_wii_disc(const std::vector<GameFile>& files, const DiscKey& title, const DiscKey& common) {
    constexpr usize kPartition = 0x50000;
    constexpr usize kData = kPartition + 0x20000;
    const auto data = make_nintendo_disc(files, true);
    std::vector<u8> out(kData);
    put_text(out, 0, "RTSE99");
    put_be32(&out[0x18], 0x5D1C9EA3);
    put_be32(&out[0x40000], 1);
    put_be32(&out[0x40004], 0x40020 >> 2U);
    put_be32(&out[0x40020], kPartition >> 2U);
    put_be32(&out[0x4FFFC], 0xC3F81A8E);
    const auto ticket = make_ticket(title, common);
    std::copy(ticket.begin(), ticket.end(), out.begin() + kPartition);
    AesCbc aes(title, AesCbc::Mode::encrypt);
    for (usize at = 0; at < data.size(); at += detail::kWiiGroupClusters * detail::kWiiClusterData) {
        std::vector<u8> group(detail::kWiiGroup);
        for (usize c = 0; c < detail::kWiiGroupClusters; ++c) {
            const usize from = std::min(data.size(), at + c * detail::kWiiClusterData);
            const usize n = std::min(data.size() - from, detail::kWiiClusterData);
            std::copy_n(
                data.begin() + static_cast<std::ptrdiff_t>(from), n,
                group.begin() + static_cast<std::ptrdiff_t>(c * detail::kWiiCluster + detail::kWiiClusterHashes));
        }
        detail::hash_wii_group(std::span<u8, detail::kWiiGroup>(group));
        EXPECT_TRUE(detail::encrypt_wii_clusters(aes, group));
        out.insert(out.end(), group.begin(), group.end());
    }
    put_be32(&out[kPartition + 0x2B8], 0x20000 >> 2U);
    put_be32(&out[kPartition + 0x2BC], static_cast<u32>((out.size() - kData) >> 2U));
    return out;
}

/// Makes a PlayStation 3 disc whose program is in an encrypted range. program gets the bytes of the program.
inline std::vector<u8> make_ps3_disc(const DiscKey* key, std::vector<u8>& program) {
    program = pattern(9000, 6);
    put_text(program, 0, std::string_view("SCE\0", 4));
    const std::string sfb = "SFB";
    IsoBuilder builder;
    /// Adds a file from memory.
    const auto add = [&builder](const std::string& path, std::vector<u8> bytes) {
        const u64 size = bytes.size();
        /// Reads bytes of the file.
        const auto read = [data = std::move(bytes)](u64 at, std::span<u8> out) -> Result<void> {
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(at), out.size(), out.begin());
            return {};
        };
        EXPECT_TRUE(builder.add_file(path, size, {}, read).ok()) << path;
    };
    add("/PS3_DISC.SFB", {sfb.begin(), sfb.end()});
    add("/PS3_GAME/USRDIR/EBOOT.BIN", program);
    IsoBuildOptions options;
    MemorySink sink(2048);
    EXPECT_TRUE(builder.build(sink, options).ok());
    std::vector<u8> disc = sink.take();
    MemorySource plain(disc, 2048);
    auto volume = open_iso9660(plain);
    EXPECT_TRUE(volume.ok());
    const u64 first = volume.value().find("/PS3_GAME/USRDIR/EBOOT.BIN").value().extents.front().block;
    const u64 end = first + (program.size() + 2047) / 2048;
    disc.resize(static_cast<usize>(end + 4) * 2048);
    put_text(disc, 2048, "PlayStation3");
    put_text(disc, 2048 + 16, "TEST-00001");
    // Two plain ranges with the encrypted range between them.
    put_be32(&disc[0], 2);
    put_be32(&disc[12], static_cast<u32>(first - 1));
    put_be32(&disc[16], static_cast<u32>(end));
    put_be32(&disc[20], static_cast<u32>(end + 3));
    for (u64 s = first; key != nullptr && s < end; ++s) {
        AesIv iv{};
        put_be32(&iv[12], static_cast<u32>(s));
        encrypt(std::span<u8>(disc).subspan(static_cast<usize>(s) * 2048, 2048), *key, iv);
    }
    return disc;
}

}  // namespace dc::fs::test

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The clusters of a Wii partition (wiibrew.org/wiki/Wii_disc): 32 KiB with a block of hashes and then the data. 64
/// clusters are a group. The hash block of a cluster has the hashes of its 31 data blocks (H0), of the H0 tables of the
/// 8 clusters of its subgroup (H1), and of the H1 tables of the 8 subgroups of its group (H2).

#include "disc_crypto.hpp"

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <span>

namespace dc::fs::detail {

/// The bytes of a cluster.
inline constexpr usize kWiiCluster = 0x8000;
/// The bytes of the hashes at the start of a cluster.
inline constexpr usize kWiiClusterHashes = 0x400;
/// The bytes of data in a cluster.
inline constexpr usize kWiiClusterData = kWiiCluster - kWiiClusterHashes;
/// The bytes of data that one H0 hash is for.
inline constexpr usize kWiiHashedBlock = 0x400;
/// The clusters of a group.
inline constexpr usize kWiiGroupClusters = 64;
/// The bytes of a group.
inline constexpr usize kWiiGroup = kWiiGroupClusters * kWiiCluster;

/// Gives the IV of the data of a cluster: bytes 3D0h to 3DFh of its encrypted hashes.
/// @param encrypted The encrypted cluster, or its first 3E0h bytes or more.
[[nodiscard]] inline AesIv wii_data_iv(std::span<const u8> encrypted) noexcept {
    AesIv iv{};
    std::copy_n(encrypted.begin() + 0x3D0, iv.size(), iv.begin());
    return iv;
}

/// Writes the H0, H1 and H2 hashes of a group from its data. The groups of a disc are always complete: the caller fills
/// a short group with zeros.
/// @param group kWiiGroup bytes. The hash block of each cluster gets zeros where it has no hash.
void hash_wii_group(std::span<u8, kWiiGroup> group);

/// Encrypts each cluster of a group.
/// @param aes The title key, for encryption.
/// @param group The clusters, a multiple of kWiiCluster bytes.
/// @return False when the build has no OpenSSL.
[[nodiscard]] bool encrypt_wii_clusters(AesCbc& aes, std::span<u8> group);

}  // namespace dc::fs::detail

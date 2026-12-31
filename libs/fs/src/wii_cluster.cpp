// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "wii_cluster.hpp"

#include <deckcast/base/crypto.hpp>

namespace dc::fs::detail {

namespace {

constexpr usize kHash = 20;
/// The hashes and the places of the tables in a hash block.
constexpr usize kH0Count = 31;
constexpr usize kH1At = 0x280;
constexpr usize kH2At = 0x340;
/// The clusters of a subgroup, and the subgroups of a group.
constexpr usize kFan = 8;

/// Writes the hash of bytes to a place.
void put_hash(std::span<const u8> bytes, u8* to) {
    const auto hash = sha1({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    std::copy(hash.begin(), hash.end(), to);
}

}  // namespace

/// From the data up: H0 of each cluster, then H1 in the first cluster of each subgroup, then H2 in the first cluster.
/// The other clusters get copies of the tables.
void hash_wii_group(std::span<u8, kWiiGroup> group) {
    /// Gives a cluster of the group.
    const auto cluster = [group](usize i) { return std::span<u8>(group).subspan(i * kWiiCluster, kWiiCluster); };
    for (usize c = 0; c < kWiiGroupClusters; ++c) {
        const auto bytes = cluster(c);
        std::fill_n(bytes.begin(), kWiiClusterHashes, u8{0});
        for (usize i = 0; i < kH0Count; ++i) {
            put_hash(bytes.subspan(kWiiClusterHashes + i * kWiiHashedBlock, kWiiHashedBlock), &bytes[i * kHash]);
        }
        put_hash(bytes.first(kH0Count * kHash), &cluster(c / kFan * kFan)[kH1At + c % kFan * kHash]);
    }
    for (usize s = 0; s < kFan; ++s) {
        put_hash(cluster(s * kFan).subspan(kH1At, kFan * kHash), &group[kH2At + s * kHash]);
    }
    for (usize c = 0; c < kWiiGroupClusters; ++c) {
        const auto to = cluster(c);
        if (c % kFan != 0) {
            const auto h1 = cluster(c / kFan * kFan).subspan(kH1At, kFan * kHash);
            std::copy(h1.begin(), h1.end(), to.begin() + kH1At);
        }
        if (c != 0) {
            std::copy_n(group.begin() + kH2At, kFan * kHash, to.begin() + kH2At);
        }
    }
}

/// The hashes first, because their encrypted bytes have the IV of the data.
bool encrypt_wii_clusters(AesCbc& aes, std::span<u8> group) {
    for (usize at = 0; at + kWiiCluster <= group.size(); at += kWiiCluster) {
        const auto cluster = group.subspan(at, kWiiCluster);
        const auto hashes = cluster.first(kWiiClusterHashes);
        const auto data = cluster.subspan(kWiiClusterHashes);
        if (!aes.run({}, hashes, hashes) || !aes.run(wii_data_iv(cluster), data, data)) {
            return false;
        }
    }
    return true;
}

}  // namespace dc::fs::detail

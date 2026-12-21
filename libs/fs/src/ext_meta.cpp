// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ext_meta.hpp"

#include <deckcast/base/hash.hpp>

#include "checksum.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <array>

namespace dc::fs::detail::ext {
namespace {

/// Gives the raw crc32c of a little-endian u32.
u32 crc32c_u32(u32 seed, u32 value) noexcept {
    std::array<u8, 4> b{};
    put_le32(b.data(), value);
    return crc32c_raw(seed, b);
}

/// Gives the raw crc32c of a little-endian u64.
u32 crc32c_u64(u32 seed, u64 value) noexcept {
    std::array<u8, 8> b{};
    put_le64(b.data(), value);
    return crc32c_raw(seed, b);
}

/// Finds the tail entry of a directory leaf: the entries must end 12 bytes before the end, where the tail is.
bool has_dir_tail(std::span<const u8> block) noexcept {
    const usize top = block.size() - 12;
    usize at = 0;
    while (at < top) {
        const u16 rec = le16(&block[at + 4]);
        if (rec < 8 || (rec & 3U) != 0) {
            return false;
        }
        at += rec;
    }
    return at == top && le32(&block[top]) == 0 && le16(&block[top + 4]) == 12 && block[top + 6] == 0 &&
           block[top + 7] == 0xDE;
}

/// Finds the count and limit of an htree node or root, as e2fsprogs does. It gives 0 when the block is not one.
usize dx_count_offset(std::span<const u8> block) noexcept {
    const u16 rec = le16(&block[4]);
    if (rec == block.size() && block[6] == 0 && block[7] == 0) {
        return 8;
    }
    if (rec == 12 && le16(&block[16]) == block.size() - 12 && le32(&block[24]) == 0 && block[29] == 8) {
        return 32;
    }
    return 0;
}

}  // namespace

namespace {

/// Tells if a value is a power of a base (1 counts).
bool power_of(u64 value, u64 base) noexcept {
    while (value > 1 && value % base == 0) {
        value /= base;
    }
    return value == 1;
}

}  // namespace

/// Reads the features of the superblock, then applies the rule of the feature.
bool group_has_super(u32 group, std::span<const u8> super) noexcept {
    if (group == 0) {
        return true;
    }
    if ((le32(&super[sb::feature_compat]) & feature::compat_sparse_super2) != 0) {
        return group == le32(&super[sb::backup_bgs]) || group == le32(&super[sb::backup_bgs + 4]);
    }
    if (group == 1 || (le32(&super[sb::feature_ro_compat]) & feature::ro_sparse_super) == 0) {
        return true;
    }
    return (group & 1U) != 0 && (power_of(group, 3) || power_of(group, 5) || power_of(group, 7));
}

/// Adds the bytes to the raw state with the Crc32c of the base library.
u32 crc32c_raw(u32 seed, std::span<const u8> bytes) noexcept {
    Crc32c c(seed);
    c.update(bytes);
    return c.state();
}

/// Reads the features and makes the seed: s_checksum_seed with CSUM_SEED, else the raw crc32c of the UUID.
Checksums::Checksums(std::span<const u8> super) {
    const u32 incompat = le32(&super[sb::feature_incompat]);
    const u32 ro = le32(&super[sb::feature_ro_compat]);
    metadata_ = (ro & feature::ro_metadata_csum) != 0;
    gdt_ = (ro & feature::ro_gdt_csum) != 0;
    std::copy_n(&super[sb::uuid], 16, uuid_.begin());
    seed_ =
        (incompat & feature::incompat_csum_seed) != 0 ? le32(&super[sb::checksum_seed]) : crc32c_raw(~u32{0}, uuid_);
}

/// Sets s_checksum to the raw crc32c of the bytes before it.
void Checksums::set_super(std::span<u8> super) const noexcept {
    if (metadata_) {
        put_le32(&super[sb::checksum], crc32c_raw(~u32{0}, super.first(sb::checksum)));
    }
}

/// Uses crc32c with the seed (METADATA_CSUM), or crc16 of the UUID, the group and the descriptor (GDT_CSUM).
void Checksums::set_group(std::span<u8> desc, u32 group) const noexcept {
    put_le16(&desc[gd::checksum], 0);
    if (metadata_) {
        const u32 c = crc32c_raw(crc32c_u32(seed_, group), desc);
        put_le16(&desc[gd::checksum], static_cast<u16>(c & 0xFFFFU));
    } else if (gdt_) {
        std::array<u8, 4> g{};
        put_le32(g.data(), group);
        u16 c = crc16_arc(uuid_, 0xFFFF);
        c = crc16_arc(g, c);
        c = crc16_arc(desc.first(gd::checksum), c);
        c = crc16_arc(desc.subspan(gd::checksum + 2), c);
        put_le16(&desc[gd::checksum], c);
    }
}

/// Gives the raw crc32c of the bitmap bytes from the seed.
u32 Checksums::bitmap(std::span<const u8> bits) const noexcept {
    return crc32c_raw(seed_, bits);
}

/// Chains the inode number and the generation onto the seed.
u32 Checksums::inode_seed(u32 number, u32 generation) const noexcept {
    return crc32c_u32(crc32c_u32(seed_, number), generation);
}

/// Clears both halves, checksums the whole inode, and stores the low half (and the high half when the inode has
/// room for it).
void Checksums::set_inode(std::span<u8> inode, u32 number) const noexcept {
    if (!metadata_) {
        return;
    }
    const bool hi = inode.size() > 128 && le16(&inode[ino::extra_isize]) >= 4;
    put_le16(&inode[ino::checksum_lo], 0);
    if (hi) {
        put_le16(&inode[ino::checksum_hi], 0);
    }
    const u32 c = crc32c_raw(inode_seed(number, le32(&inode[ino::generation])), inode);
    put_le16(&inode[ino::checksum_lo], static_cast<u16>(c & 0xFFFFU));
    if (hi) {
        put_le16(&inode[ino::checksum_hi], static_cast<u16>(c >> 16U));
    }
}

/// The tail is after eh_max entries of 12 bytes.
void Checksums::set_extent_block(std::span<u8> block, u32 seed) const noexcept {
    if (!metadata_) {
        return;
    }
    const usize tail = 12 + 12 * usize{le16(&block[4])};
    if (tail + 4 <= block.size()) {
        put_le32(&block[tail], crc32c_raw(seed, block.first(tail)));
    }
}

/// A leaf has the checksum in its tail entry; an htree node has it after limit entries, with 4 reserved bytes and 4
/// zero bytes in the sum.
void Checksums::set_dir_block(std::span<u8> block, u32 seed) const noexcept {
    if (!metadata_) {
        return;
    }
    if (has_dir_tail(block)) {
        const usize top = block.size() - 12;
        put_le32(&block[top + 8], crc32c_raw(seed, block.first(top)));
        return;
    }
    const usize at = dx_count_offset(block);
    if (at == 0) {
        return;
    }
    const usize limit = le16(&block[at]);
    const usize count = le16(&block[at + 2]);
    const usize tail = at + limit * 8;
    if (tail + 8 > block.size() || count > limit) {
        return;
    }
    const std::array<u8, 4> zero{};
    u32 c = crc32c_raw(seed, block.first(at + count * 8));
    c = crc32c_raw(c, block.subspan(tail, 4));
    c = crc32c_raw(c, zero);
    put_le32(&block[tail + 4], c);
}

/// Sums the block number and the block with h_checksum (at 16) as zeros.
void Checksums::set_xattr_block(std::span<u8> block, u64 number) const noexcept {
    if (!metadata_) {
        return;
    }
    put_le32(&block[16], 0);
    put_le32(&block[16], crc32c_raw(crc32c_u64(seed_, number), block));
}

/// Sums the inode seed, the block number and the inode slots before the tail (magic and checksum, 8 bytes).
void Checksums::set_orphan_block(std::span<u8> block, u32 seed, u64 number) const noexcept {
    if (!metadata_) {
        return;
    }
    const usize tail = block.size() - 8;
    put_le32(&block[tail + 4], crc32c_raw(crc32c_u64(seed, number), block.first(tail / 4 * 4)));
}

/// Reads eh_entries entries of 12 bytes after the header.
std::vector<Extent> read_leaf(std::span<const u8> node) {
    const usize n = std::min<usize>(le16(&node[2]), (node.size() - 12) / 12);
    std::vector<Extent> out;
    out.reserve(n);
    for (usize i = 0; i < n; ++i) {
        const u8* e = &node[12 + 12 * i];
        Extent x;
        x.logical = le32(e);
        const u16 len = le16(e + 4);
        x.unwritten = len > 32768;
        x.count = x.unwritten ? static_cast<u16>(len - 32768) : len;
        x.start = (static_cast<u64>(le16(e + 6)) << 32U) | le32(e + 8);
        out.push_back(x);
    }
    return out;
}

/// Writes the entries and the entry count; the rest of the node stays.
void write_leaf(std::span<u8> node, const std::vector<Extent>& extents) noexcept {
    put_le16(&node[2], static_cast<u16>(extents.size()));
    for (usize i = 0; i < extents.size(); ++i) {
        u8* e = &node[12 + 12 * i];
        const auto& x = extents[i];
        put_le32(e, x.logical);
        put_le16(e + 4, static_cast<u16>(x.unwritten ? x.count + 32768U : x.count));
        put_le16(e + 6, static_cast<u16>(x.start >> 32U));
        put_le32(e + 8, static_cast<u32>(x.start));
    }
}

namespace {

/// Turns a value to the left by bits.
constexpr u32 rotl(u32 value, u32 bits) noexcept {
    return (value << bits) | (value >> (32U - bits));
}

/// Gives a byte of a name as the signed or unsigned char of the hash, widened to 32 bits.
u32 hash_char(u8 c, bool is_signed) noexcept {
    return is_signed ? static_cast<u32>(static_cast<s32>(static_cast<s8>(c))) : u32{c};
}

/// Packs at most 4 * words bytes of a name into words of 32 bits, padded with a value of the length, as the hash
/// reads a name.
void pack_name(std::span<const u8> name, std::span<u32> words, bool is_signed) noexcept {
    const auto len = static_cast<u32>(name.size());
    u32 pad = (len & 0xFFU) | ((len & 0xFFU) << 8U);
    pad |= pad << 16U;
    u32 value = pad;
    usize out = 0;
    const usize take = std::min(name.size(), words.size() * 4);
    for (usize i = 0; i < take; ++i) {
        value = hash_char(name[i], is_signed) + (value << 8U);
        if (i % 4 == 3) {
            words[out++] = value;
            value = pad;
        }
    }
    if (out < words.size()) {
        words[out++] = value;
    }
    while (out < words.size()) {
        words[out++] = pad;
    }
}

/// Runs the three rounds of half MD4 on the state with 8 words of input.
void half_md4(std::span<u32, 4> state, std::span<const u32, 8> in) noexcept {
    u32 a = state[0];
    u32 b = state[1];
    u32 c = state[2];
    u32 d = state[3];
    const auto f = [](u32 x, u32 y, u32 z) { return z ^ (x & (y ^ z)); };
    const auto g = [](u32 x, u32 y, u32 z) { return (x & y) + ((x ^ y) & z); };
    const auto h = [](u32 x, u32 y, u32 z) { return x ^ y ^ z; };
    constexpr u32 k2 = 0x5A827999U;
    constexpr u32 k3 = 0x6ED9EBA1U;
    const auto step = [](auto fn, u32& w, u32 x, u32 y, u32 z, u32 input, u32 shift) {
        w = rotl(w + fn(x, y, z) + input, shift);
    };
    step(f, a, b, c, d, in[0], 3);
    step(f, d, a, b, c, in[1], 7);
    step(f, c, d, a, b, in[2], 11);
    step(f, b, c, d, a, in[3], 19);
    step(f, a, b, c, d, in[4], 3);
    step(f, d, a, b, c, in[5], 7);
    step(f, c, d, a, b, in[6], 11);
    step(f, b, c, d, a, in[7], 19);
    step(g, a, b, c, d, in[1] + k2, 3);
    step(g, d, a, b, c, in[3] + k2, 5);
    step(g, c, d, a, b, in[5] + k2, 9);
    step(g, b, c, d, a, in[7] + k2, 13);
    step(g, a, b, c, d, in[0] + k2, 3);
    step(g, d, a, b, c, in[2] + k2, 5);
    step(g, c, d, a, b, in[4] + k2, 9);
    step(g, b, c, d, a, in[6] + k2, 13);
    step(h, a, b, c, d, in[3] + k3, 3);
    step(h, d, a, b, c, in[7] + k3, 9);
    step(h, c, d, a, b, in[2] + k3, 11);
    step(h, b, c, d, a, in[6] + k3, 15);
    step(h, a, b, c, d, in[1] + k3, 3);
    step(h, d, a, b, c, in[5] + k3, 9);
    step(h, c, d, a, b, in[0] + k3, 11);
    step(h, b, c, d, a, in[4] + k3, 15);
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

/// Runs 16 rounds of TEA on the first two words of the state with 4 words of input.
void tea(std::span<u32, 4> state, std::span<const u32, 4> in) noexcept {
    u32 sum = 0;
    u32 b0 = state[0];
    u32 b1 = state[1];
    for (int n = 0; n < 16; ++n) {
        sum += 0x9E3779B9U;
        b0 += ((b1 << 4U) + in[0]) ^ (b1 + sum) ^ ((b1 >> 5U) + in[1]);
        b1 += ((b0 << 4U) + in[2]) ^ (b0 + sum) ^ ((b0 >> 5U) + in[3]);
    }
    state[0] += b0;
    state[1] += b1;
}

/// The legacy hash of ext3: a mix of each byte into two words.
u32 legacy_hash(std::span<const u8> name, bool is_signed) noexcept {
    u32 h0 = 0x12A3FE2DU;
    u32 h1 = 0x37ABE8F9U;
    for (const u8 c : name) {
        u32 h = h1 + (h0 ^ (hash_char(c, is_signed) * 7152373U));
        if ((h & 0x80000000U) != 0) {
            h -= 0x7FFFFFFFU;
        }
        h1 = h0;
        h0 = h;
    }
    return h0 << 1U;
}

}  // namespace

/// Runs the hash of the kind over the name in parts of 32 bytes (half MD4) or 16 bytes (TEA).
std::optional<u32> dx_hash(std::span<const u8> name, u32 kind, std::span<const u32, 4> seed) noexcept {
    const bool is_signed = kind < dx::unsigned_offset;
    const u32 base = is_signed ? kind : kind - dx::unsigned_offset;
    if (kind >= dx::siphash) {
        return std::nullopt;
    }
    std::array<u32, 4> state{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U};
    if (seed[0] != 0 || seed[1] != 0 || seed[2] != 0 || seed[3] != 0) {
        std::copy(seed.begin(), seed.end(), state.begin());
    }
    u32 hash = 0;
    if (base == dx::legacy) {
        hash = legacy_hash(name, is_signed);
    } else if (base == dx::half_md4) {
        std::array<u32, 8> in{};
        for (usize at = 0; at < name.size(); at += 32) {
            pack_name(name.subspan(at), in, is_signed);
            half_md4(state, in);
        }
        hash = state[1];
    } else {
        std::array<u32, 4> in{};
        for (usize at = 0; at < name.size(); at += 16) {
            pack_name(name.subspan(at), in, is_signed);
            tea(state, in);
        }
        hash = state[0];
    }
    hash &= ~1U;
    if (hash == 0xFFFFFFFEU) {
        hash = 0xFFFFFFFCU;
    }
    return hash;
}

}  // namespace dc::fs::detail::ext

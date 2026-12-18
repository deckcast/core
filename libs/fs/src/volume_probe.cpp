// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/partition_report.hpp>

#include "le_bytes.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace dc::fs {

namespace {

using detail::be32;
using detail::be64;
using detail::le16;
using detail::le32;
using detail::le64;

/// Tells if the bytes have text at an offset.
bool has(std::span<const u8> b, usize offset, std::string_view text) noexcept {
    return b.size() >= offset + text.size() && std::memcmp(b.data() + offset, text.data(), text.size()) == 0;
}

/// Gives the text of a fixed field: up to the first zero, with the spaces at the end removed, and bytes outside
/// printable ASCII as '?'.
std::string field_text(std::span<const u8> b, usize offset, usize size) {
    std::string out;
    for (usize i = offset; i < offset + size && i < b.size() && b[i] != 0; ++i) {
        out.push_back(b[i] >= 0x20 && b[i] < 0x7F ? static_cast<char>(b[i]) : '?');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Gives bytes as hexadecimal text, from the first byte to the last, or from the last to the first.
std::string hex(std::span<const u8> b, usize offset, usize size, bool reversed) {
    std::string out;
    for (usize i = 0; i < size && offset + i < b.size(); ++i) {
        std::array<char, 3> t{};
        std::snprintf(t.data(), t.size(), "%02X", b[reversed ? offset + size - 1 - i : offset + i]);
        out += t.data();
    }
    return out;
}

/// Gives a UUID of 16 bytes in the byte order of the field (big-endian, as ext, XFS and Btrfs keep it).
std::string uuid_text(std::span<const u8> b, usize offset) {
    const std::string h = hex(b, offset, 16, false);
    if (h.size() != 32) {
        return {};
    }
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

/// Tells if a value is a power of two from low to high.
bool power_of_two(u32 v, u32 low, u32 high) noexcept {
    return v >= low && v <= high && (v & (v - 1)) == 0;
}

/// Finds FAT12, FAT16 or FAT32 from the BIOS parameter block of the Microsoft FAT specification.
std::optional<VolumeSignature> probe_fat(std::span<const u8> b) {
    if (b.size() < 512 || b[510] != 0x55 || b[511] != 0xAA || (b[0] != 0xEB && b[0] != 0xE9)) {
        return std::nullopt;
    }
    const u32 bps = le16(&b[11]);
    const u32 spc = b[13];
    const u32 reserved = le16(&b[14]);
    const u32 fats = b[16];
    const u32 root_entries = le16(&b[17]);
    const u32 total16 = le16(&b[19]);
    const u32 fat16_size = le16(&b[22]);
    const u32 total32 = le32(&b[32]);
    if (!power_of_two(bps, 512, 4096) || !power_of_two(spc, 1, 128) || reserved == 0 || fats < 1 || fats > 2) {
        return std::nullopt;
    }
    const u64 total = total16 != 0 ? total16 : total32;
    const u64 fat_size = fat16_size != 0 ? fat16_size : le32(&b[36]);
    if (total == 0 || fat_size == 0) {
        return std::nullopt;
    }
    const u64 root_sectors = (u64{root_entries} * 32 + bps - 1) / bps;
    const u64 meta = reserved + fats * fat_size + root_sectors;
    if (meta >= total) {
        return std::nullopt;
    }
    const u64 clusters = (total - meta) / spc;
    VolumeSignature v;
    v.bytes = total * bps;
    const bool fat32 = fat16_size == 0;
    v.file_system = fat32 ? "FAT32" : clusters < 4085 ? "FAT12" : "FAT16";
    const usize ext = fat32 ? 64 : 36;  // The extended boot record: drive number, then the signature 29h.
    if (b[ext + 2] == 0x29) {
        v.serial = hex(b, ext + 3, 4, true);
        v.label = field_text(b, ext + 7, 11);
        if (v.label == "NO NAME") {
            v.label.clear();
        }
    }
    return v;
}

/// Finds NTFS: "NTFS    " at byte 3, the sector size at 11 and the sectors at 40.
std::optional<VolumeSignature> probe_ntfs(std::span<const u8> b) {
    if (b.size() < 512 || !has(b, 3, "NTFS    ")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "NTFS";
    v.bytes = le64(&b[40]) * le16(&b[11]);
    v.serial = hex(b, 72, 8, true);
    return v;
}

/// Finds exFAT: "EXFAT   " at byte 3, the volume length at 72 and the sector shift at 108.
std::optional<VolumeSignature> probe_exfat(std::span<const u8> b) {
    if (b.size() < 512 || !has(b, 3, "EXFAT   ") || b[108] < 9 || b[108] > 12) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "exFAT";
    v.bytes = le64(&b[72]) << b[108];
    v.serial = hex(b, 100, 4, true);
    return v;
}

/// Finds BitLocker: "-FVE-FS-" at byte 3.
std::optional<VolumeSignature> probe_bitlocker(std::span<const u8> b) {
    if (!has(b, 3, "-FVE-FS-")) {
        return std::nullopt;
    }
    return VolumeSignature{"BitLocker", 0, {}, {}};
}

/// Finds LUKS: "LUKS" BAh BEh at byte 0, with the UUID text at 168.
std::optional<VolumeSignature> probe_luks(std::span<const u8> b) {
    if (!has(b, 0, "LUKS\xBA\xBE")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = b.size() > 7 && b[7] == 2 ? "LUKS2" : "LUKS";
    v.serial = field_text(b, 168, 40);
    return v;
}

/// Finds XFS: "XFSB" at byte 0, the block size at 4 and the blocks at 8 (big-endian).
std::optional<VolumeSignature> probe_xfs(std::span<const u8> b) {
    if (b.size() < 512 || !has(b, 0, "XFSB")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "XFS";
    v.bytes = be64(&b[8]) * be32(&b[4]);
    v.serial = uuid_text(b, 32);
    v.label = field_text(b, 108, 12);
    return v;
}

/// Finds APFS: the container superblock "NXSB" at byte 32, the block size at 36 and the blocks at 40.
std::optional<VolumeSignature> probe_apfs(std::span<const u8> b) {
    if (b.size() < 512 || !has(b, 32, "NXSB")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "APFS";
    v.bytes = le64(&b[40]) * le32(&b[36]);
    v.serial = uuid_text(b, 72);
    return v;
}

/// Finds HFS+ ("H+", version 4) and HFSX ("HX", version 5) in the volume header at byte 1024.
std::optional<VolumeSignature> probe_hfsplus(std::span<const u8> b) {
    if (b.size() < 1024 + 512) {
        return std::nullopt;
    }
    const bool plus = has(b, 1024, "H+") && b[1027] == 4;
    const bool x = has(b, 1024, "HX") && b[1027] == 5;
    if (!plus && !x) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = plus ? "HFS+" : "HFSX";
    v.bytes = u64{be32(&b[1024 + 44])} * be32(&b[1024 + 40]);
    return v;
}

/// Finds ext2, ext3 and ext4: the magic EF53h at byte 1024 + 56, and the features that tell them apart.
std::optional<VolumeSignature> probe_ext(std::span<const u8> b) {
    constexpr usize s = 1024;
    if (b.size() < s + 512 || le16(&b[s + 56]) != 0xEF53) {
        return std::nullopt;
    }
    const u32 log_block = le32(&b[s + 24]);
    if (log_block > 6) {
        return std::nullopt;
    }
    const u32 compat = le32(&b[s + 92]);
    const u32 incompat = le32(&b[s + 96]);
    VolumeSignature v;
    // 40h extents, 80h 64-bit, 200h flexible block groups: ext4. 4h has_journal: ext3.
    v.file_system = (incompat & 0x2C0U) != 0 ? "ext4" : (compat & 0x4U) != 0 ? "ext3" : "ext2";
    u64 blocks = le32(&b[s + 4]);
    if ((incompat & 0x80U) != 0) {
        blocks |= u64{le32(&b[s + 0x150])} << 32U;
    }
    v.bytes = blocks * (1024ULL << log_block);
    v.serial = uuid_text(b, s + 104);
    v.label = field_text(b, s + 120, 16);
    return v;
}

/// Finds Linux swap: "SWAPSPACE2" or "SWAP-SPACE" at the end of the first page (4, 8, 16 or 64 KiB).
std::optional<VolumeSignature> probe_swap(std::span<const u8> b) {
    for (const usize page : {4096U, 8192U, 16384U, 65536U}) {
        if (has(b, page - 10, "SWAPSPACE2") || has(b, page - 10, "SWAP-SPACE")) {
            VolumeSignature v;
            v.file_system = "Linux swap";
            v.bytes = (u64{le32(&b[1024 + 4])} + 1) * page;
            v.serial = uuid_text(b, 1024 + 12);
            v.label = field_text(b, 1024 + 28, 16);
            return v;
        }
    }
    return std::nullopt;
}

/// Finds ISO 9660: "CD001" in the primary volume descriptor at byte 32768 + 1.
std::optional<VolumeSignature> probe_iso(std::span<const u8> b) {
    constexpr usize s = 32768;
    if (b.size() < s + 2048 || b[s] != 1 || !has(b, s + 1, "CD001")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "ISO 9660";
    v.bytes = u64{le32(&b[s + 80])} * le16(&b[s + 128]);
    v.label = field_text(b, s + 40, 32);
    return v;
}

/// Finds Btrfs: "_BHRfS_M" in the superblock at byte 65536 + 64.
std::optional<VolumeSignature> probe_btrfs(std::span<const u8> b) {
    constexpr usize s = 65536;
    if (b.size() < s + 512 || !has(b, s + 64, "_BHRfS_M")) {
        return std::nullopt;
    }
    VolumeSignature v;
    v.file_system = "Btrfs";
    v.bytes = le64(&b[s + 0x70]);
    v.serial = uuid_text(b, s + 0x20);
    v.label = field_text(b, s + 0x12B, 256);
    return v;
}

/// One probe: a function that knows one family of file systems.
using Probe = std::optional<VolumeSignature> (*)(std::span<const u8>);

/// The probes, in their order. The ones with a signature at byte 3 come first, because a FAT boot sector can look
/// like other boot sectors; FAT, which has no fixed text, comes after them.
constexpr std::array<Probe, 12> kProbes{probe_ntfs, probe_exfat, probe_bitlocker, probe_fat,
                                        probe_luks, probe_xfs,   probe_apfs,      probe_hfsplus,
                                        probe_ext,  probe_swap,  probe_iso,       probe_btrfs};

}  // namespace

/// Asks each probe in its order.
std::optional<VolumeSignature> probe_volume(std::span<const u8> start) {
    for (const Probe probe : kProbes) {
        if (auto found = probe(start)) {
            return found;
        }
    }
    return std::nullopt;
}

}  // namespace dc::fs

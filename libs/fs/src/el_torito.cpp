// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "el_torito.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace dc::fs::el_torito {

namespace {

/// The boot system identifier of the boot record.
constexpr std::string_view kSystemId = "EL TORITO SPECIFICATION";
/// The boot indicator of an entry that boots.
constexpr u8 kBootable = 0x88;
/// The indicator of a section header that more headers follow.
constexpr u8 kMoreHeaders = 0x90;
/// The indicator of the last section header.
constexpr u8 kLastHeader = 0x91;
/// The size of one catalog entry.
constexpr usize kEntryBytes = 32;

/// Writes a little-endian 16-bit value.
void le16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian 32-bit value.
void le32(u8* p, u32 v) noexcept {
    le16(p, v & 0xFFFFU);
    le16(p + 2, v >> 16U);
}

/// Gives the size in bytes of a floppy image of an emulation, or 0 for the other emulations.
u64 floppy_bytes(BootEmulation e) noexcept {
    switch (e) {
        case BootEmulation::floppy_1_2: return 1228800;
        case BootEmulation::floppy_1_44: return 1474560;
        case BootEmulation::floppy_2_88: return 2949120;
        case BootEmulation::none:
        case BootEmulation::hard_disk: return 0;
    }
    return 0;
}

/// Writes a boot entry: the indicator, the media type, the load segment, the system type, the sector count and the
/// block of the image.
void put_entry(u8* p, const BootEntry& e, u32 image, u8 system_type) noexcept {
    p[0] = kBootable;
    p[1] = static_cast<u8>(e.emulation);
    le16(p + 2, e.load_segment);
    p[4] = system_type;
    le16(p + 6, load_sectors(e));
    le32(p + 8, image);
}

/// Writes the 3-byte CHS address of a 512-byte sector, with 255 heads and 63 sectors for each track. A sector past
/// cylinder 1023 gets the largest address.
void put_chs(u8* p, u64 sector) noexcept {
    u64 cylinder = sector / (255 * 63);
    u64 head = (sector / 63) % 255;
    u64 s = sector % 63 + 1;
    if (cylinder > 1023) {
        cylinder = 1023;
        head = 254;
        s = 63;
    }
    p[0] = static_cast<u8>(head);
    p[1] = static_cast<u8>(s | ((cylinder >> 2U) & 0xC0U));
    p[2] = static_cast<u8>(cylinder);
}

/// Writes one partition entry: the boot flag, the type, the CHS and LBA start and the size in 512-byte sectors.
void put_partition(u8* p, bool active, u8 type, u64 start, u64 sectors) noexcept {
    p[0] = active ? 0x80 : 0x00;
    put_chs(p + 1, start);
    p[4] = type;
    put_chs(p + 5, start + sectors - 1);
    le32(p + 8, static_cast<u32>(start));
    le32(p + 12, static_cast<u32>(std::min<u64>(sectors, 0xFFFFFFFF)));
}

}  // namespace

/// Writes the code and the boot image sector, the signature, partition 1 over the whole image with code, the EFI
/// system partition, and 55 AA.
void write_hybrid_mbr(std::span<u8> sector, const Hybrid& h) {
    u8* p = sector.data();
    std::fill(p, p + 512, u8{0});
    if (!h.code.empty()) {
        std::memcpy(p, h.code.data(), std::min<usize>(h.code.size(), 432));
        le32(p + 432, h.bios_block * 4);
    }
    le32(p + 440, h.signature);
    u8* entry = p + 446;
    if (!h.code.empty()) {
        put_partition(entry, true, 0x17, 0, h.total_blocks * 4);
        entry += 16;
    }
    if (h.efi_block != 0) {
        put_partition(entry, false, 0xEF, static_cast<u64>(h.efi_block) * 4, (h.efi_bytes + 511) / 512);
    }
    p[510] = 0x55;
    p[511] = 0xAA;
}

/// Checks the count, then each entry.
Result<void> check_entries(const std::vector<BootEntry>& entries) {
    if (entries.size() > kMaxEntries) {
        return Error{ErrorCode::invalid_argument, "A boot catalog has at most 8 entries."};
    }
    for (const BootEntry& e : entries) {
        if (e.size == 0 || !e.read) {
            return Error{ErrorCode::invalid_argument, "A boot entry needs an image."};
        }
        if (static_cast<u8>(e.emulation) > static_cast<u8>(BootEmulation::hard_disk)) {
            return Error{ErrorCode::invalid_argument, "The boot emulation is not known."};
        }
        const u64 floppy = floppy_bytes(e.emulation);
        if (floppy != 0 && e.size != floppy) {
            return Error{ErrorCode::invalid_argument,
                         "A floppy boot image must be " + std::to_string(floppy) + " bytes."};
        }
        if (e.emulation == BootEmulation::hard_disk && e.size < 512) {
            return Error{ErrorCode::invalid_argument, "A hard disk boot image needs a master boot record."};
        }
        if (e.info_table && (e.emulation != BootEmulation::none || e.size < 64)) {
            return Error{ErrorCode::invalid_argument,
                         "The boot information table needs an image of 64 bytes or more with no emulation."};
        }
    }
    return {};
}

/// Writes the type 0 descriptor with "CD001", the system ID and the block of the catalog at byte 71.
void write_boot_record(std::span<u8> block, u32 catalog) {
    u8* d = block.data();
    d[0] = 0;
    std::memcpy(d + 1, "CD001", 5);
    d[6] = 1;
    std::memcpy(d + 7, kSystemId.data(), kSystemId.size());
    le32(d + 71, catalog);
}

/// Writes the validation entry and the default entry, then a section header for each run of entries of the same
/// platform, each followed by its entries.
void write_catalog(std::span<u8> block, const std::vector<BootEntry>& entries, const std::vector<u32>& images,
                   const std::vector<u8>& system_types) {
    u8* p = block.data();
    const BootEntry& first = entries.front();
    p[0] = 1;
    p[1] = static_cast<u8>(first.platform);
    std::memcpy(p + 4, first.id.data(), std::min<usize>(first.id.size(), 24));
    p[30] = 0x55;
    p[31] = 0xAA;
    u32 sum = 0;
    for (usize i = 0; i < kEntryBytes; i += 2) {
        sum += static_cast<u32>(p[i] | (p[i + 1] << 8U));
    }
    le16(p + 28, (0x10000U - (sum & 0xFFFFU)) & 0xFFFFU);
    p += kEntryBytes;
    put_entry(p, first, images[0], system_types[0]);
    p += kEntryBytes;

    for (usize i = 1; i < entries.size();) {
        usize end = i;
        while (end < entries.size() && entries[end].platform == entries[i].platform) {
            ++end;
        }
        p[0] = end == entries.size() ? kLastHeader : kMoreHeaders;
        p[1] = static_cast<u8>(entries[i].platform);
        le16(p + 2, static_cast<u32>(end - i));
        std::memcpy(p + 4, entries[i].id.data(), std::min<usize>(entries[i].id.size(), 28));
        p += kEntryBytes;
        for (; i < end; ++i) {
            put_entry(p, entries[i], images[i], system_types[i]);
            p += kEntryBytes;
        }
    }
}

/// Gives the count of the entry, the defaults for 0, or 1 for an emulated disk.
u16 load_sectors(const BootEntry& entry) noexcept {
    if (entry.emulation != BootEmulation::none) {
        return 1;
    }
    if (entry.sectors != 0) {
        return entry.sectors;
    }
    if (entry.platform == BootPlatform::x86) {
        return 4;
    }
    return static_cast<u16>(std::min<u64>((entry.size + 511) / 512, 0xFFFF));
}

/// Sums the 32-bit little-endian words from byte 64, and writes the four values.
void write_info_table(std::span<u8> image, u32 descriptor, u32 block) {
    u32 sum = 0;
    for (usize i = 64; i < image.size(); i += 4) {
        u32 word = 0;
        for (usize k = 0; k < 4 && i + k < image.size(); ++k) {
            word |= static_cast<u32>(image[i + k]) << (8U * k);
        }
        sum += word;
    }
    std::fill(image.begin() + 8, image.begin() + 64, u8{0});
    le32(image.data() + 8, descriptor);
    le32(image.data() + 12, block);
    le32(image.data() + 16, static_cast<u32>(image.size()));
    le32(image.data() + 20, sum);
}

}  // namespace dc::fs::el_torito

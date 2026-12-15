// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/pc98.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

namespace dc::fs {
namespace {

/// The offset of the D88 track table.
constexpr usize kD88Table = 0x20;
/// The size of a D88 header with 164 track entries.
constexpr u32 kD88Header = 0x2B0;
/// The size of an old D88 header with 160 track entries.
constexpr u32 kD88OldHeader = 0x2A0;
/// The bytes of a D88 sector header.
constexpr usize kD88Sector = 16;
/// The bytes of the FDI header that DeckCast writes.
constexpr u32 kFdiHeader = 4096;

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Writes a little-endian 16-bit value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian 32-bit value.
void put32(u8* p, u32 v) noexcept {
    for (u32 i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Tells if a sector size is a power of two from 128 to 8192 bytes.
bool sector_size_ok(u32 bytes) noexcept {
    return bytes >= 128 && bytes <= 8192 && (bytes & (bytes - 1)) == 0;
}

/// Gives the first track offset of a D88 table that is not 0, or 0 when all are 0.
u32 first_track(std::span<const u8> file) noexcept {
    for (usize at = kD88Table; at + 4 <= kD88OldHeader && at + 4 <= file.size(); at += 4) {
        if (const u32 o = le32(&file[at]); o != 0) {
            return o;
        }
    }
    return 0;
}

/// Checks that an image has the size of a geometry.
Result<void> check_size(std::span<const u8> image, const Pc98Geometry& g) {
    const u64 want = u64{g.cylinders} * g.heads * g.sectors * g.sector_bytes;
    if (!sector_size_ok(g.sector_bytes) || g.sectors == 0 || g.heads == 0 || g.cylinders == 0 || image.size() != want) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of the floppy geometry");
    }
    return {};
}

/// A sector of a D88 track.
struct D88Sector {
    u32 c{0};                  ///< The cylinder of the ID.
    u32 h{0};                  ///< The head of the ID.
    u32 r{0};                  ///< The sector number of the ID.
    u32 bytes{0};              ///< The size that N gives.
    u8 status{0};              ///< The status of the controller.
    std::span<const u8> data;  ///< The data.
};

/// Reads the sectors of one D88 track, from its offset to the end. It stops at a sector that does not fit.
void read_d88_track(std::span<const u8> file, usize at, usize end, std::vector<D88Sector>& out) {
    if (at + kD88Sector > end) {
        return;
    }
    const u32 count = le16(&file[at + 4]);
    for (u32 k = 0; k < count && at + kD88Sector <= end; ++k) {
        const u8* h = &file[at];
        D88Sector s{h[0], h[1], h[2], 128U << std::min<u32>(h[3], 6), h[8], {}};
        // The data size field is often wrong: take it when the next sector header follows it, else the size of N.
        u32 length = 0;
        bool found = false;
        for (const u32 candidate : {le16(h + 14), s.bytes}) {
            const usize next = at + kD88Sector + candidate;
            if (next > end) {
                continue;
            }
            if (k + 1 == count || (next + kD88Sector <= end && le16(&file[next + 4]) == count)) {
                length = candidate;
                found = true;
                break;
            }
        }
        if (!found) {
            return;
        }
        s.data = file.subspan(at + kD88Sector, length);
        out.push_back(s);
        at += kD88Sector + length;
    }
}

/// Reads a whole file.
Result<std::vector<u8>> read_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the floppy image");
    }
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Gives the extension of a file in lower case.
std::string lower_extension(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return ext;
}

}  // namespace

/// Checks the disk size, the media byte and the first track offset.
bool is_d88(std::span<const u8> file) {
    if (file.size() < kD88OldHeader) {
        return false;
    }
    const u32 size = le32(&file[0x1C]);
    const u8 media = file[0x1B];
    const bool media_ok = media == 0x00 || media == 0x10 || media == 0x20 || media == 0x30 || media == 0x40;
    const u32 first = first_track(file);
    return media_ok && size >= kD88OldHeader && size <= file.size() && (first == kD88Header || first == kD88OldHeader);
}

/// Checks that the header sizes add up to the file and that the geometry fills the data.
bool is_fdi(std::span<const u8> file) {
    if (file.size() < 32 || le32(&file[0]) != 0) {
        return false;
    }
    const u64 header = le32(&file[8]);
    const u64 data = le32(&file[12]);
    const u32 bytes = le32(&file[16]);
    const u32 sectors = le32(&file[20]);
    const u32 heads = le32(&file[24]);
    const u32 cylinders = le32(&file[28]);
    return header >= 32 && header + data == file.size() && sector_size_ok(bytes) && sectors >= 1 && sectors <= 255 &&
           heads >= 1 && heads <= 2 && cylinders >= 1 && cylinders <= 255 &&
           u64{bytes} * sectors * heads * cylinders == data;
}

/// Reads the sectors of every track and puts them in place by their IDs.
Result<Pc98Disk> decode_d88(std::span<const u8> file) {
    if (!is_d88(file)) {
        return fail(ErrorCode::parse, "The file is not a D88 floppy image");
    }
    Pc98Disk disk;
    disk.write_protected = file[0x1A] != 0;
    const char* name = reinterpret_cast<const char*>(file.data());
    disk.name.assign(name, std::find(name, name + 16, '\0'));
    const u32 header = first_track(file);
    const usize end = le32(&file[0x1C]);
    std::vector<usize> offsets;
    for (usize at = kD88Table; at < header; at += 4) {
        if (const u32 o = le32(&file[at]); o >= header && o < end) {
            offsets.push_back(o);
        }
    }
    std::vector<usize> sorted = offsets;
    std::sort(sorted.begin(), sorted.end());
    std::vector<D88Sector> sectors;
    for (const usize o : offsets) {
        const auto next = std::upper_bound(sorted.begin(), sorted.end(), o);
        read_d88_track(file, o, next == sorted.end() ? end : *next, sectors);
    }
    std::map<u32, u32> sizes;
    for (const auto& s : sectors) {
        ++sizes[s.bytes];
    }
    if (sizes.empty()) {
        return fail(ErrorCode::unsupported, "The D88 image has no sectors");
    }
    auto& g = disk.geometry;
    g.sector_bytes = std::max_element(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
                         return a.second < b.second;
                     })->first;
    g.cylinders = 0;
    g.heads = 0;
    g.sectors = 0;
    for (const auto& s : sectors) {
        if (s.bytes == g.sector_bytes && s.r >= 1 && s.h <= 1 && s.c < 100) {
            g.cylinders = std::max(g.cylinders, s.c + 1);
            g.heads = std::max(g.heads, s.h + 1);
            g.sectors = std::max(g.sectors, s.r);
        }
    }
    if (g.sectors == 0) {
        return fail(ErrorCode::unsupported, "The D88 image has no numbered sectors");
    }
    const usize total = usize{g.cylinders} * g.heads * g.sectors;
    disk.image.assign(total * g.sector_bytes, 0);
    std::vector<bool> placed(total, false);
    for (const auto& s : sectors) {
        if (s.bytes != g.sector_bytes || s.r < 1 || s.r > g.sectors || s.h >= g.heads || s.c >= g.cylinders) {
            continue;
        }
        const usize index = (usize{s.c} * g.heads + s.h) * g.sectors + (s.r - 1);
        if (placed[index]) {
            continue;
        }
        placed[index] = true;
        if (s.status != 0) {
            ++disk.bad;
        }
        const usize n = std::min<usize>(s.data.size(), g.sector_bytes);
        std::copy_n(s.data.begin(), n, disk.image.begin() + static_cast<std::ptrdiff_t>(index * g.sector_bytes));
    }
    disk.missing = static_cast<u32>(std::count(placed.begin(), placed.end(), false));
    return disk;
}

/// Writes the header, then each track with its sector headers and data.
Result<std::vector<u8>> encode_d88(std::span<const u8> image, const Pc98Geometry& g, u8 media,
                                   const std::string& name) {
    if (auto r = check_size(image, g); !r.ok()) {
        return r.error();
    }
    if (u64{g.cylinders} * g.heads > (kD88Header - kD88Table) / 4) {
        return fail(ErrorCode::invalid_argument, "A D88 image holds at most 164 track sides");
    }
    u32 n = 0;
    while ((128U << n) < g.sector_bytes) {
        ++n;
    }
    const usize track_bytes = usize{g.sectors} * (kD88Sector + g.sector_bytes);
    std::vector<u8> out(kD88Header + track_bytes * g.cylinders * g.heads, 0);
    std::copy_n(name.begin(), std::min<usize>(name.size(), 16), out.begin());
    out[0x1B] = media;
    put32(&out[0x1C], static_cast<u32>(out.size()));
    usize at = kD88Header;
    const u8* data = image.data();
    for (u32 c = 0; c < g.cylinders; ++c) {
        for (u32 h = 0; h < g.heads; ++h) {
            put32(&out[kD88Table + 4 * (usize{c} * g.heads + h)], static_cast<u32>(at));
            for (u32 r = 1; r <= g.sectors; ++r) {
                u8* s = &out[at];
                s[0] = static_cast<u8>(c);
                s[1] = static_cast<u8>(h);
                s[2] = static_cast<u8>(r);
                s[3] = static_cast<u8>(n);
                put16(s + 4, g.sectors);
                put16(s + 14, g.sector_bytes);
                std::copy_n(data, g.sector_bytes, s + kD88Sector);
                data += g.sector_bytes;
                at += kD88Sector + g.sector_bytes;
            }
        }
    }
    return out;
}

/// Takes the geometry from the header and the sectors after it.
Result<Pc98Disk> decode_fdi(std::span<const u8> file) {
    if (!is_fdi(file)) {
        return fail(ErrorCode::parse, "The file is not an FDI floppy image");
    }
    Pc98Disk disk;
    disk.geometry = {le32(&file[28]), le32(&file[24]), le32(&file[20]), le32(&file[16])};
    const auto header = static_cast<usize>(le32(&file[8]));
    disk.image.assign(file.begin() + static_cast<std::ptrdiff_t>(header), file.end());
    return disk;
}

/// Writes a header of 4096 bytes and the sectors.
Result<std::vector<u8>> encode_fdi(std::span<const u8> image, const Pc98Geometry& g) {
    if (auto r = check_size(image, g); !r.ok()) {
        return r.error();
    }
    std::vector<u8> out(kFdiHeader, 0);
    const u32 type = g.sector_bytes == 1024 || g.sectors == 15 ? 0x90 : g.sectors == 18 ? 0x30 : 0x10;
    put32(&out[4], type);
    put32(&out[8], kFdiHeader);
    put32(&out[12], static_cast<u32>(image.size()));
    put32(&out[16], g.sector_bytes);
    put32(&out[20], g.sectors);
    put32(&out[24], g.heads);
    put32(&out[28], g.cylinders);
    out.insert(out.end(), image.begin(), image.end());
    return out;
}

/// Picks 2HD for high-density track sizes.
u8 d88_media(const Pc98Geometry& g) noexcept {
    const bool high = (g.sector_bytes == 512 && g.sectors >= 15) || (g.sector_bytes == 1024 && g.sectors >= 8);
    return high ? 0x20 : 0x10;
}

/// Reads bytes per sector, sectors per track and heads, and counts the cylinders from the image size.
Result<Pc98Geometry> pc98_geometry(std::span<const u8> image) {
    if (image.size() < 512) {
        return fail(ErrorCode::parse, "The image is too small for a boot sector");
    }
    Pc98Geometry g;
    g.sector_bytes = le16(&image[11]);
    g.sectors = le16(&image[24]);
    g.heads = le16(&image[26]);
    const u64 track = u64{g.sector_bytes} * g.sectors * g.heads;
    if (!sector_size_ok(g.sector_bytes) || g.sectors == 0 || g.sectors > 255 || g.heads == 0 || g.heads > 2 ||
        image.size() % track != 0) {
        return fail(ErrorCode::parse, "The boot sector does not give the geometry of the image");
    }
    g.cylinders = static_cast<u32>(image.size() / track);
    return g;
}

/// Looks at the contents for D88 and FDI, and at the extension and size for HDM.
bool is_pc98_image_file(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size < 32 || size > (64U << 20)) {
        return false;
    }
    if (lower_extension(file) == ".hdm") {
        return size == kHdmBytes;
    }
    auto bytes = read_bytes(file);
    return bytes.ok() && (is_d88(bytes.value()) || is_fdi(bytes.value()));
}

/// Decodes the file and keeps its sectors in memory.
Result<std::unique_ptr<BlockSource>> open_pc98_source(const std::filesystem::path& file) {
    auto bytes = read_bytes(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    Result<Pc98Disk> disk = fail(ErrorCode::parse, "The file is not a D88, FDI or HDM floppy image");
    if (is_d88(bytes.value())) {
        disk = decode_d88(bytes.value());
    } else if (is_fdi(bytes.value())) {
        disk = decode_fdi(bytes.value());
    } else if (lower_extension(file) == ".hdm" && bytes.value().size() == kHdmBytes) {
        Pc98Disk hdm;
        hdm.image = std::move(bytes).value();
        disk = std::move(hdm);
    }
    if (!disk.ok()) {
        return disk.error();
    }
    const u32 block = disk.value().geometry.sector_bytes;
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(disk.value().image), block));
}

}  // namespace dc::fs

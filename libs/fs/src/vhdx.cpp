// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// VHDX, from [MS-VHDX] (Microsoft Open Specifications, revision 8.0): the file type identifier, two headers with a
// sequence number and a CRC-32C, two region tables, the log, the metadata region and the block allocation table
// (BAT). All values are little-endian; GUIDs are in their binary form. A log with entries is replayed in memory: the
// reader takes the 4 KiB pages of the active sequence in place of the pages of the file.

#include "le_bytes.hpp"
#include "text_codec.hpp"
#include "vdisk_internal.hpp"

#include <deckcast/base/hash.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dc::fs::detail {

namespace {

constexpr u64 kKiB = 1024;
constexpr u64 kMiB = 1024 * 1024;
constexpr u64 kPage = 4096;

/// A GUID in its binary form.
using Guid = std::array<u8, 16>;

/// Makes the binary form of a GUID from its fields: Data1, Data2 and Data3 little-endian, then 8 bytes.
constexpr Guid make_guid(u32 a, u16 b, u16 c, u64 d) noexcept {
    Guid g{};
    for (usize i = 0; i < 4; ++i) {
        g[i] = static_cast<u8>(a >> (8 * i));
    }
    g[4] = static_cast<u8>(b);
    g[5] = static_cast<u8>(b >> 8U);
    g[6] = static_cast<u8>(c);
    g[7] = static_cast<u8>(c >> 8U);
    for (usize i = 0; i < 8; ++i) {
        g[8 + i] = static_cast<u8>(d >> (8 * (7 - i)));
    }
    return g;
}

constexpr Guid kBatRegion = make_guid(0x2DC27766, 0xF623, 0x4200, 0x9D64115E9BFD4A08ULL);
constexpr Guid kMetadataRegion = make_guid(0x8B7CA206, 0x4790, 0x4B9A, 0xB8FE575F050F886EULL);
constexpr Guid kFileParameters = make_guid(0xCAA16737, 0xFA36, 0x4D43, 0xB3B633F0AA44E76BULL);
constexpr Guid kVirtualDiskSize = make_guid(0x2FA54224, 0xCD1B, 0x4876, 0xB2115DBED83BF4B8ULL);
constexpr Guid kVirtualDiskId = make_guid(0xBECA12AB, 0xB2E6, 0x4523, 0x93EFC309E000C746ULL);
constexpr Guid kLogicalSectorSize = make_guid(0x8141BF1D, 0xA96F, 0x4709, 0xBA47F233A8FAAB5FULL);
constexpr Guid kPhysicalSectorSize = make_guid(0xCDA348C7, 0x445D, 0x4471, 0x9CC9E9885251C556ULL);
constexpr Guid kParentLocator = make_guid(0xA8D35F2D, 0xB30B, 0x454D, 0xABF7D3D84834AB0CULL);
constexpr Guid kVhdxLocatorType = make_guid(0xB04AEFB7, 0xD19E, 0x4A81, 0xB78925B8E9445913ULL);

/// The payload block states of the BAT.
enum : u32 {
    kNotPresent = 0,
    kUndefined = 1,
    kZero = 2,
    kUnmapped = 3,
    kFullyPresent = 6,
    kPartiallyPresent = 7,
};

/// Gives the CRC-32C of bytes, with the 4 bytes of the checksum at at taken as zeros.
u32 crc32c_without(std::span<const u8> bytes, usize at) {
    Crc32c crc;
    crc.update(bytes.first(at));
    const std::array<u8, 4> zero{};
    crc.update(zero);
    crc.update(bytes.subspan(at + 4));
    return crc.value();
}

/// The pages of the active log sequence, which the reader puts over the pages of the file.
using Overlay = std::map<u64, std::vector<u8>>;

/// Reads bytes of the file with the pages of the log over them.
Result<void> read_over(RandomFile& f, const Overlay& overlay, u64 offset, std::span<u8> out) {
    if (auto r = f.read_padded(offset, out); !r.ok()) {
        return r;
    }
    if (overlay.empty()) {
        return {};
    }
    for (auto it = overlay.lower_bound(offset / kPage * kPage); it != overlay.end() && it->first < offset + out.size();
         ++it) {
        const u64 from = std::max(it->first, offset);
        const u64 to = std::min(it->first + kPage, offset + out.size());
        std::memcpy(out.data() + (from - offset), it->second.data() + (from - it->first),
                    static_cast<usize>(to - from));
    }
    return {};
}

/// One log entry that was checked: its sequence number, its tail, its length and its descriptors.
struct LogEntry {
    u64 sequence{0};  ///< The sequence number.
    u64 tail{0};      ///< The offset of the first entry of the sequence that ends with this entry.
    u64 length{0};    ///< The bytes of the entry.
    u64 flushed{0};   ///< The file size when the entry was written.
};

/// Checks the entry at an offset of the log: the signature, the GUID, the checksum, and the sequence number in each
/// descriptor and data sector.
std::optional<LogEntry> check_entry(std::span<const u8> log, u64 at, const Guid& log_guid) {
    if (at + kPage > log.size()) {
        return std::nullopt;
    }
    const u8* h = log.data() + at;
    if (std::memcmp(h, "loge", 4) != 0) {
        return std::nullopt;
    }
    LogEntry e;
    e.length = get_le(h + 8, 4);
    e.tail = get_le(h + 12, 4);
    e.sequence = get_le(h + 16, 8);
    const u64 count = get_le(h + 24, 4);
    e.flushed = get_le(h + 48, 8);
    if (e.length < kPage || e.length % kPage != 0 || at + e.length > log.size() || e.sequence == 0 ||
        std::memcmp(h + 32, log_guid.data(), 16) != 0) {
        return std::nullopt;
    }
    if (crc32c_without(log.subspan(static_cast<usize>(at), static_cast<usize>(e.length)), 4) != get_le(h + 4, 4)) {
        return std::nullopt;
    }
    const u64 descriptor_pages = (count + 2 + 127) / 128;  // The header has the room of two descriptors.
    u64 data_page = at + descriptor_pages * kPage;
    for (u64 i = 0; i < count; ++i) {
        const u8* d = h + 64 + i * 32;
        if (get_le(d + 24, 8) != e.sequence) {
            return std::nullopt;
        }
        if (std::memcmp(d, "desc", 4) == 0) {
            if (data_page + kPage > at + e.length) {
                return std::nullopt;
            }
            const u8* p = log.data() + data_page;
            if (std::memcmp(p, "data", 4) != 0 || get_le(p + 4, 4) != (e.sequence >> 32U) ||
                get_le(p + 4092, 4) != (e.sequence & 0xFFFFFFFFU)) {
                return std::nullopt;
            }
            data_page += kPage;
        } else if (std::memcmp(d, "zero", 4) != 0) {
            return std::nullopt;
        }
    }
    return e;
}

/// Finds the active sequence of the log with the steps of [MS-VHDX] 2.3.3, and puts its pages in the overlay.
Result<void> replay_log(RandomFile& f, u64 log_offset, u64 log_length, const Guid& log_guid, Overlay& overlay) {
    if (log_length == 0 || log_length > 256 * kMiB || log_offset + log_length > f.size()) {
        return fail(ErrorCode::parse, name_of(f.path()) + " has a damaged VHDX log");
    }
    std::vector<u8> log(static_cast<usize>(log_length));
    if (auto r = f.read(log_offset, log); !r.ok()) {
        return r;
    }
    struct Sequence {
        u64 tail{0};
        u64 head{0};
        u64 number{0};
        std::vector<u64> entries;
    };
    Sequence best;
    u64 current_tail = 0;
    u64 old_tail = 0;
    while (true) {
        Sequence s;
        s.tail = current_tail;
        u64 at = current_tail;
        std::optional<LogEntry> last;
        while (s.entries.size() < log_length / kPage) {
            const auto e = check_entry(log, at, log_guid);
            if (!e || (!s.entries.empty() && e->sequence != s.number + 1)) {
                break;
            }
            s.entries.push_back(at);
            s.number = e->sequence;
            last = e;
            at = (at + e->length) % log_length;
        }
        bool valid = false;
        if (last) {
            // The tail of the head entry must be one of the entries of the sequence.
            valid = std::find(s.entries.begin(), s.entries.end(), last->tail) != s.entries.end();
            if (valid && last->flushed > f.size()) {
                return fail(ErrorCode::parse, name_of(f.path()) + " is shorter than its VHDX log says");
            }
        }
        if (valid && s.number > best.number) {
            // The entries from the tail of the head entry.
            const auto from = std::find(s.entries.begin(), s.entries.end(), last->tail);
            s.entries.erase(s.entries.begin(), from);
            best = s;
        }
        if (!valid || s.entries.empty()) {
            current_tail = (current_tail + kPage) % log_length;
        } else {
            current_tail = at % log_length;
        }
        if (current_tail <= old_tail) {
            break;
        }
        old_tail = current_tail;
    }
    if (best.entries.empty()) {
        return fail(ErrorCode::parse, name_of(f.path()) + " has a VHDX log without a valid sequence");
    }
    for (const u64 at : best.entries) {
        const u8* h = log.data() + at;
        const u64 count = get_le(h + 24, 4);
        const u64 descriptor_pages = (count + 2 + 127) / 128;
        u64 data_page = at + descriptor_pages * kPage;
        for (u64 i = 0; i < count; ++i) {
            const u8* d = h + 64 + i * 32;
            if (std::memcmp(d, "desc", 4) == 0) {
                const u64 target = get_le(d + 16, 8);
                std::vector<u8> page(log.begin() + static_cast<std::ptrdiff_t>(data_page),
                                     log.begin() + static_cast<std::ptrdiff_t>(data_page + kPage));
                std::memcpy(page.data(), d + 8, 8);         // The leading bytes.
                std::memcpy(page.data() + 4092, d + 4, 4);  // The trailing bytes.
                overlay[target] = std::move(page);
                data_page += kPage;
            } else {
                const u64 length = get_le(d + 8, 8);
                const u64 target = get_le(d + 16, 8);
                for (u64 p = 0; p < length; p += kPage) {
                    overlay[target + p] = std::vector<u8>(kPage, 0);
                }
            }
        }
    }
    return {};
}

/// A VHDX file: the BAT, the sector bitmaps of a differencing disk, and the pages of the log.
class VhdxSource final : public DiskSource {
public:
    /// Keeps the BAT and the layout.
    VhdxSource(VirtualDiskInfo info, std::vector<std::unique_ptr<RandomFile>> files, std::vector<u64> bat, u32 block,
               u64 chunk_ratio, bool differencing, Overlay overlay)
        : DiskSource(std::move(info), std::move(files)),
          bat_(std::move(bat)),
          block_(block),
          ratio_(chunk_ratio),
          differencing_(differencing),
          overlay_(std::move(overlay)) {}

protected:
    /// The state of the payload block gives the place; a partly present block has a bit for each sector.
    Result<DiskRun> locate(u64 offset) override {
        const u64 b = offset / block_;
        const u64 in_block = offset % block_;
        const u64 left = std::min<u64>(block_ - in_block, info_.size - offset);
        const u64 index = b + b / ratio_;
        const u64 entry = index < bat_.size() ? bat_[static_cast<usize>(index)] : 0;
        const u32 state = static_cast<u32>(entry & 7U);
        const u64 at = (entry >> 20U) * kMiB;
        switch (state) {
            case kFullyPresent: return DiskRun{RunKind::data, left, 0, at + in_block};
            case kPartiallyPresent: {
                const u64 chunk = b / ratio_;
                const u64 sb_index = (chunk + 1) * ratio_ + chunk;
                const u64 sb = sb_index < bat_.size() ? bat_[static_cast<usize>(sb_index)] : 0;
                if ((sb & 7U) != 6) {
                    return fail(ErrorCode::parse, name_of(path()) + " has a block without its sector bitmap");
                }
                // The bit of each sector of the chunk, bit 0 of byte 0 first.
                const u64 sector_bytes = info_.sector_bytes;
                const u64 first = (offset % (ratio_ * block_)) / sector_bytes;
                const u64 last = first + (left + sector_bytes - 1) / sector_bytes;
                const u64 bitmap_at = (sb >> 20U) * kMiB;
                const auto bit = [&](u64 s) -> Result<u32> {
                    const u64 page = (bitmap_at + s / 8) / kPage * kPage;
                    if (page != bitmap_page_) {
                        bitmap_.resize(kPage);
                        if (auto r = read_over(file(0), overlay_, page, bitmap_); !r.ok()) {
                            return r.error();
                        }
                        bitmap_page_ = page;
                    }
                    return static_cast<u32>((bitmap_[static_cast<usize>((bitmap_at + s / 8) - page)] >> (s % 8)) & 1U);
                };
                auto b0 = bit(first);
                if (!b0.ok()) {
                    return b0.error();
                }
                u64 s = first + 1;
                while (s < last) {
                    auto bs = bit(s);
                    if (!bs.ok()) {
                        return bs.error();
                    }
                    if (bs.value() != b0.value()) {
                        break;
                    }
                    ++s;
                }
                const u64 length = std::min<u64>((s - first) * sector_bytes - offset % sector_bytes, left);
                if (b0.value() != 0) {
                    return DiskRun{RunKind::data, length, 0, at + in_block};
                }
                return DiskRun{RunKind::parent, length, 0, 0};
            }
            case kNotPresent: return DiskRun{differencing_ ? RunKind::parent : RunKind::zero, left, 0, 0};
            case kUndefined:
            case kZero:
            case kUnmapped:
            default: return DiskRun{RunKind::zero, left, 0, 0};
        }
    }

private:
    std::vector<u64> bat_;
    u32 block_;
    u64 ratio_;
    bool differencing_;
    Overlay overlay_;
    std::vector<u8> bitmap_;
    u64 bitmap_page_{~u64{0}};
};

}  // namespace

/// The current header, the region table, the log, the metadata items, then the BAT.
Result<std::unique_ptr<DiskSource>> open_vhdx(std::unique_ptr<RandomFile> f, int depth) {
    const std::string name = name_of(f->path());
    std::vector<u8> header;
    u64 best_sequence = 0;
    for (u64 at : {64 * kKiB, 128 * kKiB}) {
        std::vector<u8> h(static_cast<usize>(kPage));
        if (!f->read(at, h).ok() || std::memcmp(h.data(), "head", 4) != 0 || crc32c_without(h, 4) != get_le(&h[4], 4)) {
            continue;
        }
        const u64 sequence = get_le(&h[8], 8);
        if (header.empty() || sequence > best_sequence) {
            header = h;
            best_sequence = sequence;
        }
    }
    if (header.empty()) {
        return fail(ErrorCode::parse, name + " has no valid VHDX header");
    }
    if (get_le(&header[66], 2) != 1) {
        return fail(ErrorCode::unsupported, name + " has a VHDX version that Dub does not know");
    }
    Guid log_guid{};
    std::memcpy(log_guid.data(), &header[48], 16);
    Overlay overlay;
    if (std::any_of(log_guid.begin(), log_guid.end(), [](u8 b) { return b != 0; })) {
        if (get_le(&header[64], 2) != 0) {
            return fail(ErrorCode::unsupported, name + " has a VHDX log version that Dub does not know");
        }
        if (auto r = replay_log(*f, get_le(&header[72], 8), get_le(&header[68], 4), log_guid, overlay); !r.ok()) {
            return r.error();
        }
    }
    // The region table: the first copy, else the second.
    std::vector<u8> regions(static_cast<usize>(64 * kKiB));
    bool table_ok = false;
    for (u64 at : {192 * kKiB, 256 * kKiB}) {
        if (read_over(*f, overlay, at, regions).ok() && std::memcmp(regions.data(), "regi", 4) == 0 &&
            crc32c_without(regions, 4) == get_le(&regions[4], 4)) {
            table_ok = true;
            break;
        }
    }
    if (!table_ok) {
        return fail(ErrorCode::parse, name + " has no valid VHDX region table");
    }
    u64 bat_at = 0;
    u64 bat_length = 0;
    u64 meta_at = 0;
    u64 meta_length = 0;
    const u64 count = std::min<u64>(get_le(&regions[8], 4), 2047);
    for (u64 i = 0; i < count; ++i) {
        const u8* e = &regions[static_cast<usize>(16 + i * 32)];
        if (std::memcmp(e, kBatRegion.data(), 16) == 0) {
            bat_at = get_le(e + 16, 8);
            bat_length = get_le(e + 24, 4);
        } else if (std::memcmp(e, kMetadataRegion.data(), 16) == 0) {
            meta_at = get_le(e + 16, 8);
            meta_length = get_le(e + 24, 4);
        } else if (get_le(e + 28, 4) & 1U) {
            return fail(ErrorCode::unsupported, name + " has a required VHDX region that Dub does not know");
        }
    }
    if (bat_at == 0 || meta_at == 0 || meta_length < 64 * kKiB || meta_length > 256 * kMiB) {
        return fail(ErrorCode::parse, name + " has no VHDX BAT or metadata region");
    }
    std::vector<u8> meta(static_cast<usize>(meta_length));
    if (auto r = read_over(*f, overlay, meta_at, meta); !r.ok()) {
        return r.error();
    }
    if (std::memcmp(meta.data(), "metadata", 8) != 0) {
        return fail(ErrorCode::parse, name + " has a damaged VHDX metadata table");
    }
    const auto item = [&](const Guid& id) -> std::span<const u8> {
        const u64 n = std::min<u64>(get_le(&meta[10], 2), 2047);
        for (u64 i = 0; i < n; ++i) {
            const u8* e = &meta[static_cast<usize>(32 + i * 32)];
            if (std::memcmp(e, id.data(), 16) == 0 && (e[24] & 1U) == 0) {
                const u64 at = get_le(e + 16, 4);
                const u64 length = get_le(e + 20, 4);
                if (at + length <= meta.size()) {
                    return std::span<const u8>(meta).subspan(static_cast<usize>(at), static_cast<usize>(length));
                }
            }
        }
        return {};
    };
    {
        // A required item that Dub does not know stops the open.
        const u64 n = std::min<u64>(get_le(&meta[10], 2), 2047);
        for (u64 i = 0; i < n; ++i) {
            const u8* e = &meta[static_cast<usize>(32 + i * 32)];
            const bool required = (e[24] & 4U) != 0;
            bool known = false;
            for (const Guid* g : {&kFileParameters, &kVirtualDiskSize, &kVirtualDiskId, &kLogicalSectorSize,
                                  &kPhysicalSectorSize, &kParentLocator}) {
                known = known || std::memcmp(e, g->data(), 16) == 0;
            }
            if (required && !known) {
                return fail(ErrorCode::unsupported, name + " has a required VHDX metadata item that Dub does not know");
            }
        }
    }
    const auto params = item(kFileParameters);
    const auto disk_size = item(kVirtualDiskSize);
    const auto logical = item(kLogicalSectorSize);
    if (params.size() < 8 || disk_size.size() < 8 || logical.size() < 4) {
        return fail(ErrorCode::parse, name + " has no VHDX file parameters, size or sector size");
    }
    const auto block = static_cast<u32>(get_le(params.data(), 4));
    const bool has_parent = (get_le(params.data() + 4, 4) & 2U) != 0;
    const u64 size = get_le(disk_size.data(), 8);
    const auto sector = static_cast<u32>(get_le(logical.data(), 4));
    if (block < kMiB || block > 256 * kMiB || (block & (block - 1)) != 0 || (sector != 512 && sector != 4096) ||
        size == 0 || size > (u64{64} << 40U)) {
        return fail(ErrorCode::parse, name + " has damaged VHDX file parameters");
    }
    const u64 ratio = (u64{1} << 23U) * sector / block;
    const u64 payload = (size + block - 1) / block;
    const u64 entries = has_parent ? ((payload + ratio - 1) / ratio) * (ratio + 1) : payload + (payload - 1) / ratio;
    if (entries * 8 > bat_length) {
        return fail(ErrorCode::parse, name + " has a VHDX BAT that is too small");
    }
    std::vector<u8> raw(static_cast<usize>(entries * 8));
    if (auto r = read_over(*f, overlay, bat_at, raw); !r.ok()) {
        return r.error();
    }
    std::vector<u64> bat(static_cast<usize>(entries));
    for (usize i = 0; i < bat.size(); ++i) {
        bat[i] = get_le(&raw[i * 8], 8);
    }
    VirtualDiskInfo info;
    info.format = VirtualDiskFormat::vhdx;
    info.size = size;
    info.sector_bytes = sector;
    info.block_bytes = block;
    info.kind = has_parent ? "differencing" : ((get_le(params.data() + 4, 4) & 1U) != 0 ? "fixed" : "dynamic");
    std::vector<std::filesystem::path> candidates;
    if (has_parent) {
        const auto loc = item(kParentLocator);
        if (loc.size() < 20 || std::memcmp(loc.data(), kVhdxLocatorType.data(), 16) != 0) {
            return fail(ErrorCode::unsupported, name + " has a parent locator that Dub does not know");
        }
        const u64 pairs = get_le(loc.data() + 18, 2);
        std::map<std::string, std::string> values;
        for (u64 i = 0; i < pairs && 20 + (i + 1) * 12 <= loc.size(); ++i) {
            const u8* e = loc.data() + 20 + i * 12;
            const u64 ko = get_le(e, 4);
            const u64 vo = get_le(e + 4, 4);
            const u64 kl = get_le(e + 8, 2);
            const u64 vl = get_le(e + 10, 2);
            if (ko + kl > loc.size() || vo + vl > loc.size()) {
                continue;
            }
            values[utf16_bytes_to_utf8(loc.subspan(static_cast<usize>(ko), static_cast<usize>(kl)), false, true)] =
                utf16_bytes_to_utf8(loc.subspan(static_cast<usize>(vo), static_cast<usize>(vl)), false, true);
        }
        for (const char* key : {"relative_path", "absolute_win32_path", "volume_path"}) {
            if (const auto it = values.find(key); it != values.end()) {
                candidates.push_back(foreign_path(it->second, f->path()));
                if (std::string(key) != "relative_path") {
                    // A path of another computer: the same name in the folder of the child.
                    candidates.push_back(f->path().parent_path() / candidates.back().filename());
                }
            }
        }
    }
    const std::filesystem::path path = f->path();
    std::vector<std::unique_ptr<RandomFile>> files;
    files.push_back(std::move(f));
    auto source = std::make_unique<VhdxSource>(std::move(info), std::move(files), std::move(bat), block, ratio,
                                               has_parent, std::move(overlay));
    if (has_parent) {
        auto parent = open_parent(candidates, path, depth);
        if (!parent.ok()) {
            return parent.error();
        }
        source->set_parent(std::move(parent).value());
    }
    return std::unique_ptr<DiskSource>(std::move(source));
}

/// The header section (identifier, two headers, two region tables), an empty log at 1 MiB, the metadata region at
/// 2 MiB, the BAT at 3 MiB, then the payload blocks that are not zeros, each at a multiple of 1 MiB.
Result<void> write_vhdx(const DiskWrite& w) {
    const u32 block = w.options.block_bytes == 0 ? static_cast<u32>(2 * kMiB) : w.options.block_bytes;
    if (block < kMiB || block > 256 * kMiB || (block & (block - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The VHDX block size must be a power of 2 from 1 MiB to 256 MiB");
    }
    if (w.size > (u64{64} << 40U)) {
        return fail(ErrorCode::invalid_argument, "A VHDX disk can have at most 64 TiB");
    }
    const u64 sector = 512;
    const u64 ratio = (u64{1} << 23U) * sector / block;
    const u64 payload = (w.size + block - 1) / block;
    const u64 entries = payload + (payload - 1) / ratio;
    const u64 bat_bytes = (entries * 8 + kMiB - 1) / kMiB * kMiB;
    const u64 log_at = kMiB;
    const u64 meta_at = 2 * kMiB;
    const u64 bat_at = 3 * kMiB;
    auto created = OutputFile::create(w.file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    // The file type identifier and the creator.
    std::vector<u8> ident(static_cast<usize>(64 * kKiB), 0);
    std::memcpy(ident.data(), "vhdxfile", 8);
    const auto creator = utf8_to_utf16le("DeckCast Dub");
    std::memcpy(&ident[8], creator.data(), creator.size());
    if (auto r = out.append(ident); !r.ok()) {
        return r;
    }
    // Two headers with sequence numbers 1 and 2; the second one is current.
    const auto file_guid = random_uuid();
    const auto data_guid = random_uuid();
    for (u64 seq = 1; seq <= 2; ++seq) {
        std::vector<u8> h(static_cast<usize>(64 * kKiB), 0);
        std::memcpy(h.data(), "head", 4);
        put_le(&h[8], seq, 8);
        std::memcpy(&h[16], file_guid.data(), 16);
        std::memcpy(&h[32], data_guid.data(), 16);
        put_le(&h[64], 0, 2);
        put_le(&h[66], 1, 2);
        put_le(&h[68], kMiB, 4);
        put_le(&h[72], log_at, 8);
        put_le(&h[4], crc32c_without(std::span<const u8>(h).first(static_cast<usize>(kPage)), 4), 4);
        if (auto r = out.append(h); !r.ok()) {
            return r;
        }
    }
    // Two region tables.
    std::vector<u8> regions(static_cast<usize>(64 * kKiB), 0);
    std::memcpy(regions.data(), "regi", 4);
    put_le(&regions[8], 2, 4);
    std::memcpy(&regions[16], kBatRegion.data(), 16);
    put_le(&regions[32], bat_at, 8);
    put_le(&regions[40], bat_bytes, 4);
    put_le(&regions[44], 1, 4);
    std::memcpy(&regions[48], kMetadataRegion.data(), 16);
    put_le(&regions[64], meta_at, 8);
    put_le(&regions[72], kMiB, 4);
    put_le(&regions[76], 1, 4);
    put_le(&regions[4], crc32c_without(regions, 4), 4);
    for (int i = 0; i < 2; ++i) {
        if (auto r = out.append(regions); !r.ok()) {
            return r;
        }
    }
    // The metadata region: the table, then the items from 64 KiB.
    std::vector<u8> meta(static_cast<usize>(kMiB), 0);
    std::memcpy(meta.data(), "metadata", 8);
    put_le(&meta[10], 5, 2);
    u64 item_at = 64 * kKiB;
    usize entry = 0;
    const auto add_item = [&](const Guid& id, std::span<const u8> value, u8 flags) {
        u8* e = &meta[32 + entry * 32];
        std::memcpy(e, id.data(), 16);
        put_le(e + 16, item_at, 4);
        put_le(e + 20, value.size(), 4);
        e[24] = flags;
        std::memcpy(&meta[static_cast<usize>(item_at)], value.data(), value.size());
        item_at += (value.size() + 7) / 8 * 8;
        ++entry;
    };
    constexpr u8 kIsVirtualDisk = 2;
    constexpr u8 kIsRequired = 4;
    std::array<u8, 8> params{};
    put_le(&params[0], block, 4);
    add_item(kFileParameters, params, kIsRequired);
    std::array<u8, 8> size_value{};
    put_le(&size_value[0], w.size, 8);
    add_item(kVirtualDiskSize, size_value, kIsVirtualDisk | kIsRequired);
    const auto disk_id = random_uuid();
    add_item(kVirtualDiskId, disk_id, kIsVirtualDisk | kIsRequired);
    std::array<u8, 4> logical{};
    put_le(&logical[0], sector, 4);
    add_item(kLogicalSectorSize, logical, kIsVirtualDisk | kIsRequired);
    std::array<u8, 4> physical{};
    put_le(&physical[0], 4096, 4);
    add_item(kPhysicalSectorSize, physical, kIsVirtualDisk | kIsRequired);
    if (auto r = out.write_at(meta_at, meta); !r.ok()) {
        return r;
    }
    if (auto r = out.extend(bat_at + bat_bytes); !r.ok()) {
        return r;
    }
    std::vector<u8> bat(static_cast<usize>(entries * 8), 0);
    std::vector<u8> data(block);
    for (u64 b = 0; b < payload; ++b) {
        if (is_cancelled(w.cancel)) {
            return cancelled();
        }
        const u64 n = std::min<u64>(block, w.size - b * block);
        std::fill(data.begin(), data.end(), u8{0});
        auto got = read_source_block(w, b * block, std::span<u8>(data).first(static_cast<usize>(n)));
        if (!got.ok()) {
            return got.error();
        }
        const u64 index = b + b / ratio;
        if (got.value()) {
            const u64 at = (out.size() + kMiB - 1) / kMiB * kMiB;
            if (auto r = out.write_at(at, data); !r.ok()) {
                return r;
            }
            put_le(&bat[static_cast<usize>(index * 8)], (at / kMiB) << 20U | kFullyPresent, 8);
        } else {
            put_le(&bat[static_cast<usize>(index * 8)], kZero, 8);
        }
        report(w.progress, b + 1, payload);
    }
    if (auto r = out.write_at(bat_at, bat); !r.ok()) {
        return r;
    }
    return out.commit();
}

}  // namespace dc::fs::detail

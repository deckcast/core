// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Compound File Binary reader, from the Microsoft Open Specification [MS-CFB] "Compound File Binary File Format".
// The section names in the comments are the names of [MS-CFB]. Windows Installer files (MSI, MSM, MSP), Office 97
// to 2003 documents, Outlook messages and thumbnail caches use this format.

#include "archive_internal.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The signature of a compound file (2.2 "Compound File Header").
constexpr std::array<u8, 8> kSignature{0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
/// The bytes of the header.
constexpr usize kHeaderBytes = 512;
/// The sector numbers that are not sectors (2.1 "Compound File Sector Numbers and Types").
constexpr u32 kMaxRegularSector = 0xFFFFFFFA;
/// The end of a chain.
constexpr u32 kEndOfChain = 0xFFFFFFFE;
/// No stream, in a directory entry (NOSTREAM).
constexpr u32 kNoStream = 0xFFFFFFFF;
/// The bytes of a directory entry (2.6 "Compound File Directory Sectors").
constexpr usize kEntryBytes = 128;
/// The object types of directory entries.
constexpr u8 kStorage = 1;
/// A stream object.
constexpr u8 kStream = 2;
/// The root storage object.
constexpr u8 kRoot = 5;
/// The most sectors of the FAT that the reader loads: 2^24 entries a sector of 4 KiB give 64 TiB.
constexpr u64 kMaxFatSectors = u64{1} << 20;
/// The 100-ns intervals from 1601-01-01 to 1970-01-01.
constexpr u64 kFiletimeToUnix = 116444736000000000ULL;
/// The characters of the Windows Installer stream names, in the order of their codes.
constexpr std::string_view kMsiAlphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._";

/// Gives a little-endian u32.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(get_le(p, 4));
}

/// Appends a code point as UTF-8.
void append_utf8(std::string& out, u32 cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/// Tells if a UTF-16 unit is a character of a Windows Installer stream name (two packed characters, one character or
/// the "!" of a table).
bool is_msi_unit(u16 unit) noexcept {
    return unit >= 0x3800 && unit <= 0x4840;
}

/// Gives the name of a directory entry in UTF-8. Windows Installer packs the names of its streams in the units
/// 0x3800 to 0x4840; the reader unpacks them. A control character (for example the 5 of "\x05SummaryInformation")
/// becomes "[5]". "/" and "\" become "_", so that each name is one part of a path.
std::string entry_name(const std::vector<u16>& units) {
    std::string out;
    for (usize i = 0; i < units.size(); ++i) {
        const u16 u = units[i];
        if (u >= 0x3800 && u < 0x4800) {
            const u32 c = u - 0x3800U;
            out.push_back(kMsiAlphabet[c & 0x3F]);
            out.push_back(kMsiAlphabet[(c >> 6) & 0x3F]);
        } else if (u >= 0x4800 && u < 0x4840) {
            out.push_back(kMsiAlphabet[u - 0x4800U]);
        } else if (u == 0x4840) {
            out.push_back('!');
        } else if (u < 0x20) {
            out += "[" + std::to_string(u) + "]";
        } else if (u == '/' || u == '\\') {
            out.push_back('_');
        } else if (u >= 0xD800 && u < 0xDC00 && i + 1 < units.size() && units[i + 1] >= 0xDC00 &&
                   units[i + 1] < 0xE000) {
            append_utf8(out, 0x10000U + ((u - 0xD800U) << 10) + (units[i + 1] - 0xDC00U));
            ++i;
        } else if (u >= 0xD800 && u < 0xE000) {
            append_utf8(out, 0xFFFD);
        } else {
            append_utf8(out, u);
        }
    }
    return out;
}

/// Gives the date of a FILETIME (100-ns intervals since 1601-01-01, UTC). 0 gives no date.
DateTime date_from_filetime(u64 filetime) {
    if (filetime < kFiletimeToUnix) {
        return {};
    }
    return date_from_unix(static_cast<s64>((filetime - kFiletimeToUnix) / 10'000'000ULL));
}

/// A directory entry, as the file has it.
struct DirEntry {
    std::vector<u16> name;  ///< The name, without the terminating zero.
    u8 type{0};             ///< 0 unused, 1 storage, 2 stream, 5 root.
    u32 left{kNoStream};    ///< The left sibling.
    u32 right{kNoStream};   ///< The right sibling.
    u32 child{kNoStream};   ///< The child (the root of the tree of a storage).
    u64 modified{0};        ///< The modification time (FILETIME).
    u32 start{0};           ///< The first sector of the stream.
    u64 size{0};            ///< The bytes of the stream.
};

/// A compound file, read as an archive: each storage is a folder and each stream is a file.
class CfbArchive final : public Archive {
public:
    /// Reads the header, the FAT, the directory and the mini FAT, and lists the streams.
    static Result<std::unique_ptr<Archive>> open(std::unique_ptr<RandomFile> file, const ArchiveOptions& options) {
        auto out = std::unique_ptr<CfbArchive>(new CfbArchive(std::move(file)));
        if (auto ok = out->load(options); !ok) {
            return ok.error();
        }
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads a stream through its chain of sectors, or of mini sectors when it is smaller than the cutoff.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size() || entries_[index].folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of the compound file");
        }
        if (fork != ArchiveFork::data) {
            return usize{0};
        }
        const Stream& s = streams_[index];
        if (offset >= s.size) {
            return usize{0};
        }
        const usize want = static_cast<usize>(std::min<u64>(out.size(), s.size - offset));
        auto chain = chain_of(index);
        if (!chain) {
            return chain.error();
        }
        const std::vector<u32>& sectors = *chain.value();
        const u64 unit = s.mini ? mini_sector_size_ : sector_size_;
        usize done = 0;
        while (done < want) {
            const u64 at = offset + done;
            const u64 n_index = at / unit;
            if (n_index >= sectors.size()) {
                return fail(ErrorCode::parse, "A stream of the compound file is shorter than its size");
            }
            const u64 in_unit = at % unit;
            // Sectors that follow each other in the file are read in one piece.
            u64 run = 1;
            while (!s.mini && n_index + run < sectors.size() &&
                   sectors[static_cast<usize>(n_index + run)] == sectors[static_cast<usize>(n_index)] + run &&
                   run * unit - in_unit < want - done) {
                ++run;
            }
            const usize n = static_cast<usize>(std::min<u64>(want - done, run * unit - in_unit));
            Result<void> ok = s.mini ? read_mini(sectors[static_cast<usize>(n_index)], in_unit, out.subspan(done, n))
                                     : file_->read(sector_offset(sectors[static_cast<usize>(n_index)]) + in_unit,
                                                   out.subspan(done, n));
            if (!ok) {
                return ok.error();
            }
            done += n;
        }
        return done;
    }

private:
    /// Where the bytes of a stream are.
    struct Stream {
        u32 start{0};      ///< The first sector or mini sector.
        u64 size{0};       ///< The bytes.
        bool mini{false};  ///< The stream is in the mini stream.
    };

    /// Keeps the file.
    explicit CfbArchive(std::unique_ptr<RandomFile> file) : file_(std::move(file)) {}

    /// Gives the byte offset of a sector: the header takes the place of sector -1.
    [[nodiscard]] u64 sector_offset(u32 sector) const noexcept { return (u64{sector} + 1) * sector_size_; }

    /// Follows a chain of a table (the FAT or the mini FAT) from a start sector. A loop, a sector outside the table
    /// and a chain that is too long give parse.
    static Result<std::vector<u32>> follow(const std::vector<u32>& table, u32 start, u64 max_length) {
        std::vector<u32> out;
        u32 at = start;
        while (at != kEndOfChain) {
            if (at > kMaxRegularSector || at >= table.size()) {
                return fail(ErrorCode::parse, "A chain of the compound file points outside its table");
            }
            if (out.size() >= max_length || out.size() >= table.size()) {
                return fail(ErrorCode::parse, "A chain of the compound file makes a loop");
            }
            out.push_back(at);
            at = table[at];
        }
        return out;
    }

    /// Reads all sectors of a chain into one buffer.
    Result<std::vector<u8>> read_chain(const std::vector<u32>& chain) {
        std::vector<u8> out(chain.size() * sector_size_);
        for (usize i = 0; i < chain.size(); ++i) {
            if (auto ok = file_->read_padded(sector_offset(chain[i]),
                                             std::span<u8>(out).subspan(i * sector_size_, sector_size_));
                !ok) {
                return ok.error();
            }
        }
        return out;
    }

    /// Reads bytes of a mini sector from the mini stream.
    Result<void> read_mini(u32 mini_sector, u64 in_sector, std::span<u8> out) {
        const u64 at = u64{mini_sector} * mini_sector_size_ + in_sector;
        const u64 sector_index = at / sector_size_;
        if (sector_index >= mini_stream_.size()) {
            return fail(ErrorCode::parse, "A mini sector of the compound file is outside the mini stream");
        }
        // A mini sector never crosses a sector of the mini stream: both sizes are powers of two.
        return file_->read(sector_offset(mini_stream_[static_cast<usize>(sector_index)]) + at % sector_size_, out);
    }

    /// Gives the chain of a stream, and keeps the chain of the last stream.
    Result<const std::vector<u32>*> chain_of(usize index) {
        if (cached_index_ == index) {
            return &cached_chain_;
        }
        const Stream& s = streams_[index];
        const u64 unit = s.mini ? mini_sector_size_ : sector_size_;
        auto chain = follow(s.mini ? mini_fat_ : fat_, s.start, (s.size + unit - 1) / unit + 1);
        if (!chain) {
            return chain.error();
        }
        cached_chain_ = std::move(chain.value());
        cached_index_ = index;
        return &cached_chain_;
    }

    /// Reads the header (2.2), the FAT through the DIFAT (2.3 and 2.5), the directory (2.6), the mini FAT (2.4) and
    /// the tree of the directory.
    Result<void> load(const ArchiveOptions& options) {
        std::array<u8, kHeaderBytes> h{};
        if (file_->size() < kHeaderBytes) {
            return fail(ErrorCode::parse, "The file is too small for a compound file");
        }
        if (auto ok = file_->read(0, h); !ok) {
            return ok.error();
        }
        if (!std::equal(kSignature.begin(), kSignature.end(), h.begin()) || get_le(&h[28], 2) != 0xFFFE) {
            return fail(ErrorCode::parse, "The file is not a compound file");
        }
        const auto major = static_cast<u16>(get_le(&h[26], 2));
        const auto sector_shift = static_cast<u16>(get_le(&h[30], 2));
        const auto mini_shift = static_cast<u16>(get_le(&h[32], 2));
        if (!((major == 3 && sector_shift == 9) || (major == 4 && sector_shift == 12)) || mini_shift != 6) {
            return fail(ErrorCode::parse, "The compound file has a version or a sector size that is not valid");
        }
        sector_size_ = u32{1} << sector_shift;
        mini_sector_size_ = u32{1} << mini_shift;
        const u32 fat_sectors = le32(&h[44]);
        const u32 first_dir = le32(&h[48]);
        mini_cutoff_ = le32(&h[56]);
        const u32 first_mini_fat = le32(&h[60]);
        const u32 mini_fat_sectors = le32(&h[64]);
        u32 difat_at = le32(&h[68]);
        const u32 difat_sectors = le32(&h[72]);
        const u64 file_sectors = file_->size() / sector_size_ + 1;
        if (fat_sectors > kMaxFatSectors || fat_sectors > file_sectors || difat_sectors > file_sectors ||
            mini_fat_sectors > file_sectors) {
            return fail(ErrorCode::parse, "The compound file header gives too many sectors");
        }

        // The DIFAT: 109 entries in the header, then a chain of DIFAT sectors.
        std::vector<u32> fat_list;
        for (usize i = 0; i < 109 && fat_list.size() < fat_sectors; ++i) {
            fat_list.push_back(le32(&h[76 + 4 * i]));
        }
        std::vector<u8> sector(sector_size_);
        const usize per_difat = sector_size_ / 4 - 1;
        for (u32 n = 0; fat_list.size() < fat_sectors; ++n) {
            if (n >= difat_sectors || difat_at > kMaxRegularSector) {
                return fail(ErrorCode::parse, "The DIFAT of the compound file is cut off");
            }
            if (auto ok = file_->read_padded(sector_offset(difat_at), sector); !ok) {
                return ok.error();
            }
            for (usize i = 0; i < per_difat && fat_list.size() < fat_sectors; ++i) {
                fat_list.push_back(le32(&sector[4 * i]));
            }
            difat_at = le32(&sector[4 * per_difat]);
        }

        // The FAT.
        fat_.reserve(static_cast<usize>(fat_sectors) * (sector_size_ / 4));
        for (const u32 s : fat_list) {
            if (s > kMaxRegularSector) {
                return fail(ErrorCode::parse, "The compound file names a FAT sector that is not valid");
            }
            if (auto ok = file_->read_padded(sector_offset(s), sector); !ok) {
                return ok.error();
            }
            for (usize i = 0; i < sector_size_ / 4; ++i) {
                fat_.push_back(le32(&sector[4 * i]));
            }
        }

        // The directory.
        auto dir_chain = follow(fat_, first_dir, fat_.size());
        if (!dir_chain) {
            return dir_chain.error();
        }
        auto dir_bytes = read_chain(dir_chain.value());
        if (!dir_bytes) {
            return dir_bytes.error();
        }
        const usize count = dir_bytes.value().size() / kEntryBytes;
        if (count == 0) {
            return fail(ErrorCode::parse, "The compound file has no directory");
        }
        std::vector<DirEntry> dir(count);
        for (usize i = 0; i < count; ++i) {
            const u8* e = dir_bytes.value().data() + i * kEntryBytes;
            DirEntry& d = dir[i];
            const usize name_bytes = std::min<usize>(static_cast<usize>(get_le(e + 64, 2)), 64);
            for (usize k = 0; k + 1 < name_bytes; k += 2) {
                const auto unit = static_cast<u16>(get_le(e + k, 2));
                if (unit == 0) {
                    break;
                }
                d.name.push_back(unit);
            }
            d.type = e[66];
            d.left = le32(e + 68);
            d.right = le32(e + 72);
            d.child = le32(e + 76);
            d.modified = get_le(e + 108, 8);
            d.start = le32(e + 116);
            // Version 3 files can have any value in the high 32 bits of the size.
            d.size = major == 3 ? get_le(e + 120, 4) : get_le(e + 120, 8);
        }
        if (dir[0].type != kRoot) {
            return fail(ErrorCode::parse, "The first directory entry of the compound file is not the root");
        }

        // The mini FAT and the mini stream (the stream of the root entry).
        if (mini_fat_sectors > 0 && first_mini_fat <= kMaxRegularSector) {
            auto mini_chain = follow(fat_, first_mini_fat, fat_.size());
            if (!mini_chain) {
                return mini_chain.error();
            }
            auto bytes = read_chain(mini_chain.value());
            if (!bytes) {
                return bytes.error();
            }
            for (usize i = 0; i + 4 <= bytes.value().size(); i += 4) {
                mini_fat_.push_back(le32(&bytes.value()[i]));
            }
        }
        if (dir[0].size > 0 && dir[0].start <= kMaxRegularSector) {
            auto ministream = follow(fat_, dir[0].start, (dir[0].size + sector_size_ - 1) / sector_size_ + 1);
            if (!ministream) {
                return ministream.error();
            }
            mini_stream_ = std::move(ministream.value());
        }

        // The tree: each storage has a red-black tree of its children. The reader only walks it.
        bool msi = false;
        std::vector<std::pair<u32, std::string>> stack{{dir[0].child, std::string()}};
        std::unordered_set<u32> seen{0};
        while (!stack.empty()) {
            auto [id, parent] = std::move(stack.back());
            stack.pop_back();
            if (id == kNoStream) {
                continue;
            }
            if (id >= dir.size() || !seen.insert(id).second) {
                return fail(ErrorCode::parse, "The directory tree of the compound file is damaged");
            }
            if (entries_.size() >= options.max_entries) {
                return fail(ErrorCode::parse, "The compound file has too many entries");
            }
            const DirEntry& d = dir[id];
            stack.emplace_back(d.left, parent);
            stack.emplace_back(d.right, parent);
            if (d.type != kStorage && d.type != kStream) {
                continue;
            }
            msi = msi || std::any_of(d.name.begin(), d.name.end(), is_msi_unit);
            ArchiveEntry a;
            a.path = parent.empty() ? entry_name(d.name) : parent + "/" + entry_name(d.name);
            a.folder = d.type == kStorage;
            a.modified = date_from_filetime(d.modified);
            Stream s;
            if (!a.folder) {
                a.size = d.size;
                s.start = d.start;
                s.size = d.size;
                s.mini = d.size < mini_cutoff_;
                if (s.mini && d.size > u64{mini_stream_.size()} * sector_size_) {
                    return fail(ErrorCode::parse, "A small stream of the compound file is outside the mini stream");
                }
            } else {
                stack.emplace_back(d.child, a.path);
            }
            entries_.push_back(std::move(a));
            streams_.push_back(s);
        }
        info_.format = msi ? ArchiveFormat::msi : ArchiveFormat::cfb;
        const auto moved = finish_entries();
        std::vector<Stream> streams(entries_.size());
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] < streams.size()) {
                streams[moved[i]] = streams_[i];
            }
        }
        streams_ = std::move(streams);
        return {};
    }

    std::unique_ptr<RandomFile> file_;
    u32 sector_size_{512};
    u32 mini_sector_size_{64};
    u32 mini_cutoff_{4096};
    std::vector<u32> fat_;
    std::vector<u32> mini_fat_;
    std::vector<u32> mini_stream_;   // The sectors of the mini stream, in order.
    std::vector<Stream> streams_;    // By entry index.
    usize cached_index_{~usize{0}};  // The entry of cached_chain_.
    std::vector<u32> cached_chain_;
};

}  // namespace

/// Tells if the first bytes of a file are the signature of a compound file.
bool sniff_cfb(std::span<const u8> head) noexcept {
    return head.size() >= kSignature.size() && std::equal(kSignature.begin(), kSignature.end(), head.begin());
}

/// Opens a compound file as an archive.
Result<std::unique_ptr<Archive>> open_cfb(const std::filesystem::path& file, const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    return CfbArchive::open(std::move(opened.value()), options);
}

}  // namespace dc::fs::detail

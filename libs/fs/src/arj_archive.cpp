// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The ARJ reader, from "ARJ TECHNICAL INFORMATION" (TECHNOTE.TXT, September 2001) of ARJ Software for the headers.
// Methods 1 to 3 use the LZH static Huffman format with 17 position symbols (lzh.cpp, from the UEFI specification).
// Method 4 has no public description; its format came from the output of the arj program for chosen inputs (a black
// box). No ARJ source code was read.

#include "archive_internal.hpp"
#include "image_io.hpp"
#include "lzh.hpp"

#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The largest basic header ("maximum header size is 2600").
constexpr usize kMaxHeader = 2600;
/// The bytes of the fixed part of a local file header (first_hdr_size up to the extra data).
constexpr usize kFileHeader = 30;
/// The bytes that the reader searches for the first header of a self-extracting archive.
constexpr u64 kSfxSearch = u64{1} << 20;

/// The arj flags of a file.
constexpr u8 kGarbled = 0x01;
/// The file goes on in the next volume.
constexpr u8 kVolume = 0x04;
/// The file starts in an earlier volume.
constexpr u8 kExtFile = 0x08;
/// The main header flag of names in the ANSI code page.
constexpr u8 kAnsiPage = 0x02;

/// The host OS values.
constexpr u8 kUnix = 2;

/// The file types.
constexpr u8 kBinary = 0;
/// A 7-bit text file.
constexpr u8 kText = 1;
/// A folder.
constexpr u8 kDirectory = 3;

/// The Unicode code points of the bytes 80h to FFh of code page 437 (the OEM code page of MS-DOS).
constexpr std::array<u16, 128> kCp437High{
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE,
    0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6,
    0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA,
    0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB, 0x2591, 0x2592, 0x2593, 0x2502,
    0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514,
    0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
    0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C,
    0x2588, 0x2584, 0x258C, 0x2590, 0x2580, 0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320,
    0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

/// The Unicode code points of the bytes 80h to 9Fh of Windows code page 1252 (A0h to FFh are Latin-1).
constexpr std::array<u16, 32> kCp1252High{
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

/// Reads a little-endian 16-bit value.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8));
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

/// Gives a parse error for a damaged ARJ archive.
Error bad_arj(const std::string& what) {
    return Error{ErrorCode::parse, "The ARJ archive is damaged: " + what};
}

/// Gives the CRC-32 of bytes.
u32 crc32_of(std::span<const u8> bytes) noexcept {
    cd::Crc32 crc;
    crc.update(bytes);
    return crc.value();
}

/// Appends a code point to UTF-8 text.
void put_utf8(std::string& out, u32 c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

/// Tells if bytes are UTF-8 text with a byte that is not ASCII.
bool utf8_name(std::span<const u8> bytes) noexcept {
    bool high = false;
    for (usize i = 0; i < bytes.size();) {
        const u8 b = bytes[i];
        usize more = 0;
        if (b < 0x80) {
            ++i;
            continue;
        }
        if ((b & 0xE0) == 0xC0 && b >= 0xC2) {
            more = 1;
        } else if ((b & 0xF0) == 0xE0) {
            more = 2;
        } else if ((b & 0xF8) == 0xF0 && b <= 0xF4) {
            more = 3;
        } else {
            return false;
        }
        if (i + more >= bytes.size()) {
            return false;
        }
        for (usize k = 1; k <= more; ++k) {
            if ((bytes[i + k] & 0xC0) != 0x80) {
                return false;
            }
        }
        high = true;
        i += more + 1;
    }
    return high;
}

/// Gives the UTF-8 path of a stored name: UTF-8 when it is valid UTF-8, else code page 1252 (with the ANSI flag) or
/// 437. The names of MS-DOS, OS/2 and Windows hosts use "\" between the parts.
std::string arj_path(std::span<const u8> name, bool ansi, bool dos) {
    if (utf8_name(name)) {
        std::string out(name.begin(), name.end());
        if (dos) {
            std::replace(out.begin(), out.end(), '\\', '/');
        }
        return out;
    }
    std::string out;
    for (const u8 b : name) {
        if (b == '\\' && dos) {
            out.push_back('/');
        } else if (b < 0x80) {
            out.push_back(static_cast<char>(b));
        } else if (ansi) {
            put_utf8(out, b < 0xA0 ? kCp1252High[b - 0x80] : b);
        } else {
            put_utf8(out, kCp437High[b - 0x80]);
        }
    }
    return out;
}

/// Gives the date of an MS-DOS date and time (the time stamp format of TECHNOTE.TXT). 0 gives no date.
DateTime dos_date(u32 stamp) noexcept {
    DateTime d;
    if (stamp == 0) {
        return d;
    }
    const u32 date = stamp >> 16;
    d.year = static_cast<int>(1980 + (date >> 9));
    d.month = static_cast<int>(std::clamp((date >> 5) & 0x0FU, 1U, 12U));
    d.day = static_cast<int>(std::clamp(date & 0x1FU, 1U, 31U));
    d.hour = static_cast<int>(std::min((stamp >> 11) & 0x1FU, 23U));
    d.minute = static_cast<int>(std::min((stamp >> 5) & 0x3FU, 59U));
    d.second = static_cast<int>(std::min((stamp & 0x1FU) * 2U, 59U));
    return d;
}

/// Where the data of a file is, and how to read it.
struct ArjFile {
    u64 offset{0};  ///< The file offset of the compressed data.
    u64 packed{0};  ///< The bytes of the compressed data.
    u8 method{0};   ///< The method (0 stored, 1 to 3 LZH, 4 fastest).
    u8 flags{0};    ///< The arj flags of the file.
    u32 crc{0};     ///< The CRC-32 of the original data.
};

/// A header of the archive: its basic header bytes and the offset after its extended headers.
struct ArjHeader {
    std::vector<u8> basic;  ///< The basic header (first_hdr_size up to the comment), or empty at the end.
    u64 next{0};            ///< The offset after the header and its extended headers.
};

/// An ARJ archive: the files of its local file headers.
class ArjArchive final : public Archive {
public:
    /// Finds the main header, then reads the local file headers.
    static Result<std::unique_ptr<Archive>> open(std::unique_ptr<RandomFile> file, const ArchiveOptions& options) {
        auto out = std::unique_ptr<ArjArchive>(new ArjArchive(std::move(file), options));
        if (auto ok = out->load(); !ok) {
            return ok.error();
        }
        const auto moved = out->finish_entries();
        std::vector<ArjFile> data(out->entries_.size());
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] < data.size()) {
                data[moved[i]] = out->data_[i];
            }
        }
        out->data_ = std::move(data);
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads a stored file from the archive, or a compressed file from its expanded data.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size() || entries_[index].folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of the ARJ archive");
        }
        const ArchiveEntry& e = entries_[index];
        const ArjFile& f = data_[index];
        if (fork != ArchiveFork::data || offset >= e.size || out.empty()) {
            return usize{0};
        }
        if ((f.flags & kGarbled) != 0) {
            return fail(ErrorCode::unsupported,
                        "The file of the ARJ archive is encrypted, and the reader does not "
                        "decrypt ARJ files");
        }
        if ((f.flags & (kVolume | kExtFile)) != 0) {
            return fail(ErrorCode::unsupported, "The file goes on in another volume of the ARJ archive");
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), e.size - offset));
        if (f.method == 0) {
            if (offset + n > f.packed) {
                return bad_arj("a stored file is shorter than its size");
            }
            if (auto ok = file_->read(f.offset + offset, out.first(n)); !ok) {
                return ok.error();
            }
            return n;
        }
        if (f.method > 4) {
            return fail(ErrorCode::unsupported, "The file uses an unknown ARJ method");
        }
        if (auto ok = expand(index); !ok) {
            return ok.error();
        }
        std::copy_n(cache_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        return n;
    }

private:
    /// Keeps the file.
    ArjArchive(std::unique_ptr<RandomFile> file, const ArchiveOptions& options)
        : file_(std::move(file)), options_(options) {}

    /// Reads a header at an offset: the id, the size, the basic header and its CRC, and the extended headers.
    Result<ArjHeader> header(u64 at) {
        std::array<u8, 4> h{};
        if (at > file_->size() || file_->size() - at < 4) {
            return bad_arj("the archive ends before a header");
        }
        if (auto ok = file_->read(at, h); !ok) {
            return ok.error();
        }
        if (h[0] != 0x60 || h[1] != 0xEA) {
            return bad_arj("a header has no header id");
        }
        const usize size = le16(&h[2]);
        ArjHeader out;
        if (size == 0) {
            out.next = at + 4;
            return out;
        }
        if (size > kMaxHeader || file_->size() - at < 4 + size + 4) {
            return bad_arj("a header has a wrong size");
        }
        std::vector<u8> bytes(size + 4);
        if (auto ok = file_->read(at + 4, bytes); !ok) {
            return ok.error();
        }
        if (crc32_of(std::span<const u8>(bytes).first(size)) != le32(&bytes[size])) {
            return bad_arj("the CRC of a header is wrong");
        }
        bytes.resize(size);
        u64 next = at + 4 + size + 4;
        for (int k = 0; k < 64; ++k) {
            std::array<u8, 2> e{};
            if (next > file_->size() || file_->size() - next < 2) {
                return bad_arj("the archive ends in an extended header");
            }
            if (auto ok = file_->read(next, e); !ok) {
                return ok.error();
            }
            const u64 ext = le16(e.data());
            next += 2;
            if (ext == 0) {
                break;
            }
            next += ext + 4;
        }
        out.basic = std::move(bytes);
        out.next = next;
        return out;
    }

    /// Gives the offset of the main header: 0, or after the executable of a self-extracting archive (the search of
    /// TECHNOTE.TXT: a header id, a size of 2600 or less, and a correct CRC).
    Result<u64> find_start() {
        std::array<u8, 2> id{};
        if (auto ok = file_->read_padded(0, id); !ok) {
            return ok.error();
        }
        if (id[0] == 0x60 && id[1] == 0xEA) {
            return u64{0};
        }
        const u64 limit = std::min(file_->size(), kSfxSearch);
        std::vector<u8> head(static_cast<usize>(limit));
        if (auto ok = file_->read(0, head); !ok) {
            return ok.error();
        }
        for (usize at = 0; at + 4 < head.size(); ++at) {
            if (head[at] != 0x60 || head[at + 1] != 0xEA) {
                continue;
            }
            const usize size = le16(&head[at + 2]);
            if (size < kFileHeader || size > kMaxHeader || at + 4 + size + 4 > head.size()) {
                continue;
            }
            const auto basic = std::span<const u8>(head).subspan(at + 4, size);
            if (crc32_of(basic) == le32(&head[at + 4 + size]) && basic[6] == 2) {
                return static_cast<u64>(at);
            }
        }
        return fail(ErrorCode::parse, "The file is not an ARJ archive");
    }

    /// Reads the main header and the local file headers up to the end header.
    Result<void> load() {
        auto start = find_start();
        if (!start) {
            return start.error();
        }
        auto main = header(start.value());
        if (!main) {
            return main.error();
        }
        const std::vector<u8>& m = main.value().basic;
        if (m.size() < kFileHeader || m[0] > m.size() || m[6] != 2) {
            return fail(ErrorCode::parse, "The file is not an ARJ archive");
        }
        ansi_ = (m[4] & kAnsiPage) != 0;
        info_.format = ArchiveFormat::arj;
        u64 at = main.value().next;
        while (true) {
            auto h = header(at);
            if (!h) {
                return h.error();
            }
            if (h.value().basic.empty()) {
                break;
            }
            if (auto ok = add_file(h.value()); !ok) {
                return ok;
            }
            at = h.value().next + (h.value().basic.empty() ? 0 : packed_);
            if (at > file_->size()) {
                return bad_arj("the compressed data of a file is outside the archive");
            }
        }
        return {};
    }

    /// Adds the entry of a local file header, and keeps the place of its data in packed_.
    Result<void> add_file(const ArjHeader& h) {
        const std::vector<u8>& b = h.basic;
        const usize first = b[0];
        if (first < kFileHeader || first > b.size()) {
            return bad_arj("a file header is too small");
        }
        packed_ = le32(&b[12]);
        const auto names = std::span<const u8>(b).subspan(first);
        const auto end = std::find(names.begin(), names.end(), u8{0});
        const auto name = names.first(static_cast<usize>(end - names.begin()));
        const u8 host = b[3];
        const u8 type = b[6];
        if (type != kBinary && type != kText && type != kDirectory) {
            return {};  // A volume label or a chapter label.
        }
        if (entries_.size() >= options_.max_entries) {
            return fail(ErrorCode::parse, "The ARJ archive has more entries than the limit");
        }
        ArchiveEntry e;
        e.path = arj_path(name, ansi_, host != kUnix);
        e.folder = type == kDirectory;
        e.size = e.folder ? 0 : le32(&b[16]);
        const u32 stamp = le32(&b[8]);
        e.modified = host == kUnix ? date_from_unix(static_cast<s64>(stamp)) : dos_date(stamp);
        if (host == kUnix) {
            e.mode = (le16(&b[26]) & 07777U) | (e.folder ? 0040000U : 0100000U);
        }
        e.encrypted = (b[4] & kGarbled) != 0;
        info_.encrypted = info_.encrypted || e.encrypted;
        ArjFile f;
        f.offset = h.next;
        f.packed = packed_;
        f.method = b[5];
        f.flags = b[4];
        f.crc = le32(&b[20]);
        if (f.method != 0 && !e.folder && !filter_added_) {
            info_.filters.emplace_back("ARJ");
            filter_added_ = true;
        }
        entries_.push_back(std::move(e));
        data_.push_back(f);
        return {};
    }

    /// Expands a file of methods 1 to 4 into cache_ and checks its CRC-32. The last file stays in the cache.
    Result<void> expand(usize index) {
        if (cached_ == index) {
            return {};
        }
        const ArjFile& f = data_[index];
        const u64 size = entries_[index].size;
        if (size > options_.max_memory_bytes || f.packed > options_.max_memory_bytes) {
            return fail(ErrorCode::unsupported, "The file of the ARJ archive is larger than the memory limit");
        }
        std::vector<u8> packed(static_cast<usize>(f.packed));
        if (auto ok = file_->read(f.offset, packed); !ok) {
            return ok;
        }
        cached_ = ~usize{0};
        cache_.assign(static_cast<usize>(size), 0);
        auto ok = f.method == 4 ? arj_fast_decode(packed, cache_) : lzh_decode(packed, cache_, LzhParams{});
        if (!ok) {
            return ok;
        }
        if (crc32_of(cache_) != f.crc) {
            return bad_arj("the CRC of a file is wrong");
        }
        cached_ = index;
        return {};
    }

    std::unique_ptr<RandomFile> file_;
    ArchiveOptions options_;
    bool ansi_{false};           // The names use code page 1252, not 437.
    bool filter_added_{false};   // info_.filters has "ARJ".
    u64 packed_{0};              // The compressed bytes of the last file header.
    std::vector<ArjFile> data_;  // By entry.
    std::vector<u8> cache_;      // The expanded data of the last file.
    usize cached_{~usize{0}};    // Its entry.
};

}  // namespace

/// Checks the header id, the size and the CRC of the main header at the start of the file.
bool sniff_arj(std::span<const u8> head) noexcept {
    if (head.size() < 8 || head[0] != 0x60 || head[1] != 0xEA) {
        return false;
    }
    const usize size = le16(&head[2]);
    if (size < kFileHeader || size > kMaxHeader || head.size() < 4 + size + 4) {
        return false;
    }
    return crc32_of(head.subspan(4, size)) == le32(&head[4 + size]) && head[4 + 6] == 2;
}

/// Checks "MZ" at the start and the identification string of the ARJ self-extraction modules (TECHNOTE.TXT).
bool arj_sfx(std::span<const u8> head) noexcept {
    if (head.size() < 8 || head[0] != 'M' || head[1] != 'Z') {
        return false;
    }
    static constexpr std::array<u8, 6> kId{'a', 'R', 'J', 's', 'f', 'X'};
    const auto part = head.first(std::min<usize>(head.size(), 1000));
    return std::search(part.begin(), part.end(), kId.begin(), kId.end()) != part.end();
}

/// Opens the file and reads the headers.
Result<std::unique_ptr<Archive>> open_arj(const std::filesystem::path& file, const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    return ArjArchive::open(std::move(opened.value()), options);
}

}  // namespace dc::fs::detail

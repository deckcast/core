// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Macintosh file formats: MacBinary I, II and III (from the MacBinary II and III descriptions), BinHex 4.0
// (RFC 1741) and AppleSingle and AppleDouble (RFC 1740). Each file holds one Macintosh file: a data fork, a resource
// fork and its Finder facts.

#include "archive_internal.hpp"
#include "image_io.hpp"

#include <deckcast/fs/hfs.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The size of the MacBinary header and the unit that the forks are padded to.
constexpr u64 kMacBinaryBlock = 128;
/// The largest fork that a MacBinary header can give (the format has 32-bit lengths; real files are much smaller).
constexpr u64 kMaxMacBinaryFork = 0x7FFFFFFF;
/// The MacBinary III signature at byte 102: "mBIN".
constexpr std::array<u8, 4> kMbinSignature{'m', 'B', 'I', 'N'};
/// The first line of a BinHex 4.0 file.
constexpr std::string_view kBinHexLine = "(This file must be converted with BinHex";
/// The 64 characters of BinHex 4.0, in the order of their 6-bit values.
constexpr std::string_view kBinHexAlphabet = "!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr";
/// The run-length marker of BinHex 4.0.
constexpr u8 kBinHexRun = 0x90;
/// The magic number of AppleSingle.
constexpr u32 kAppleSingle = 0x00051600;
/// The magic number of AppleDouble.
constexpr u32 kAppleDouble = 0x00051607;
/// The AppleSingle entry IDs that the reader uses.
constexpr u32 kAsDataFork = 1;
/// The resource fork entry.
constexpr u32 kAsResourceFork = 2;
/// The real name entry.
constexpr u32 kAsRealName = 3;
/// The file dates entry (version 2).
constexpr u32 kAsDates = 8;
/// The Finder info entry.
constexpr u32 kAsFinderInfo = 9;
/// The seconds from 1904-01-01 (the Macintosh epoch) to 1970-01-01.
constexpr s64 kMacEpochTo1970 = 2082844800;
/// The seconds from 1970-01-01 to 2000-01-01 (the AppleSingle version 2 epoch).
constexpr s64 k2000From1970 = 946684800;
/// The largest Macintosh file name.
constexpr usize kMaxMacName = 63;

/// Makes the table of the XMODEM CRC-16: the CRC of each byte value.
constexpr std::array<u16, 256> make_crc16_table() {
    std::array<u16, 256> table{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i << 8;
        for (int k = 0; k < 8; ++k) {
            c = (c & 0x8000U) != 0 ? (c << 1) ^ 0x1021U : c << 1;
        }
        table[i] = static_cast<u16>(c);
    }
    return table;
}
/// The table of the XMODEM CRC-16.
constexpr std::array<u16, 256> kCrc16Table = make_crc16_table();

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>(get_be(p, 2));
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) noexcept {
    return static_cast<u32>(get_be(p, 4));
}

/// Rounds a size up to a multiple of 128 bytes.
u64 pad128(u64 bytes) noexcept {
    return (bytes + kMacBinaryBlock - 1) / kMacBinaryBlock * kMacBinaryBlock;
}

}  // namespace

/// Gives the date of a Macintosh time (seconds since 1904-01-01, local time). 0 gives no date.
DateTime mac_date(u32 seconds) {
    return seconds == 0 ? DateTime{} : date_from_unix(static_cast<s64>(seconds) - kMacEpochTo1970);
}

/// Gives the name of a Macintosh file as one part of a path: Mac Roman to UTF-8, "/" (allowed in Macintosh names)
/// to ":".
std::string mac_name(std::span<const u8> bytes) {
    std::string name = mac_roman_to_utf8(bytes);
    std::replace(name.begin(), name.end(), '/', ':');
    return name;
}

/// Gives the four Finder characters of a type or a creator.
std::string four_cc(const u8* p) {
    return mac_roman_to_utf8(std::span<const u8>(p, 4));
}

namespace {

/// Gives the name of a file without the AppleDouble "._" at the start or the ".adf" at the end.
std::string base_name(const std::filesystem::path& file) {
    std::string name = file.filename().string();
    if (name.starts_with("._") && name.size() > 2) {
        return name.substr(2);
    }
    if (name.size() > 4 && (name.ends_with(".adf") || name.ends_with(".ADF"))) {
        return name.substr(0, name.size() - 4);
    }
    if (const auto stem = file.stem().string(); !stem.empty()) {
        return stem;
    }
    return name;
}

/// The facts of a MacBinary header.
struct MacBinaryHeader {
    int version{1};     ///< 1, 2 or 3.
    u64 data_start{0};  ///< The first byte of the data fork.
    u64 data{0};        ///< The bytes of the data fork.
    u64 resource{0};    ///< The bytes of the resource fork.
};

/// Reads a MacBinary header. It gives false when the bytes are not a MacBinary header of a file of size bytes.
bool parse_macbinary(std::span<const u8> h, u64 size, MacBinaryHeader& out) {
    if (h.size() < kMacBinaryBlock || size < kMacBinaryBlock || h[0] != 0 || h[74] != 0 || h[82] != 0) {
        return false;
    }
    if (h[1] == 0 || h[1] > kMaxMacName) {
        return false;
    }
    const u64 data = be32(&h[83]);
    const u64 resource = be32(&h[87]);
    if (data > kMaxMacBinaryFork || resource > kMaxMacBinaryFork) {
        return false;
    }
    const bool crc_ok = crc16_xmodem(h.first(124)) == be16(&h[124]);
    const bool mbin = std::equal(kMbinSignature.begin(), kMbinSignature.end(), h.begin() + 102);
    int version = 1;
    u64 secondary = 0;
    if (crc_ok && h[123] >= 129) {
        version = (mbin || h[122] >= 130) ? 3 : 2;
        secondary = be16(&h[120]);
    } else if (mbin) {
        version = 3;
        secondary = be16(&h[120]);
    } else {
        // MacBinary I has no check value: bytes 99 to 127 are zero.
        if (!std::all_of(h.begin() + 99, h.begin() + 128, [](u8 b) { return b == 0; })) {
            return false;
        }
    }
    const u64 data_start = kMacBinaryBlock + pad128(secondary);
    const u64 resource_start = data_start + pad128(data);
    // The last fork is often not padded to 128 bytes at the end of the file.
    const u64 end = resource == 0 ? data_start + data : resource_start + resource;
    if (end > size || (data == 0 && resource == 0 && size > kMacBinaryBlock * 1024)) {
        return false;
    }
    out = {version, data_start, data, resource};
    return true;
}

/// Tells if a byte is a character that BinHex 4.0 skips between the data characters.
bool binhex_space(u8 c) noexcept {
    return c == '\r' || c == '\n' || c == '\t' || c == ' ';
}

/// Finds the ':' that starts the data of a BinHex file. It gives the index after it, or text.size().
usize binhex_start(std::string_view text) {
    usize from = text.find(kBinHexLine);
    if (from == std::string_view::npos) {
        // A file with no first line: the data starts with ":" at the start of a line.
        from = 0;
        while (from < text.size()) {
            if (text[from] == ':' && (from == 0 || text[from - 1] == '\n' || text[from - 1] == '\r')) {
                return from + 1;
            }
            const usize next = text.find('\n', from);
            if (next == std::string_view::npos) {
                return text.size();
            }
            from = next + 1;
        }
        return text.size();
    }
    const usize colon = text.find(':', from + kBinHexLine.size());
    return colon == std::string_view::npos ? text.size() : colon + 1;
}

/// The decoded parts of a BinHex 4.0 file.
struct BinHexFile {
    std::string name;          ///< The name of the file (UTF-8).
    std::string type;          ///< The Finder type.
    std::string creator;       ///< The Finder creator.
    u16 flags{0};              ///< The Finder flags.
    std::vector<u8> data;      ///< The data fork.
    std::vector<u8> resource;  ///< The resource fork.
};

/// Decodes the 6-bit characters and the runs of a BinHex 4.0 file into bytes. It stops at the closing ':' or when
/// the output has limit bytes.
Result<std::vector<u8>> binhex_bytes(std::string_view text, usize start, u64 limit) {
    std::array<s8, 256> value{};
    value.fill(-1);
    for (usize i = 0; i < kBinHexAlphabet.size(); ++i) {
        value[static_cast<u8>(kBinHexAlphabet[i])] = static_cast<s8>(i);
    }
    std::vector<u8> out;
    out.reserve(text.size() * 3 / 4);
    u32 bits = 0;
    int count = 0;
    bool run = false;
    bool closed = false;
    /// Adds one decoded byte and expands a run of the byte before it.
    const auto put = [&](u8 b) -> Result<void> {
        if (run) {
            run = false;
            if (b == 0) {
                out.push_back(kBinHexRun);
            } else {
                if (out.empty()) {
                    return fail(ErrorCode::parse, "The BinHex file has a run with no byte before it");
                }
                const u8 last = out.back();
                out.insert(out.end(), static_cast<usize>(b - 1), last);
            }
        } else if (b == kBinHexRun) {
            run = true;
        } else {
            out.push_back(b);
        }
        if (out.size() > limit) {
            return fail(ErrorCode::unsupported, "The BinHex file is too large to decode");
        }
        return {};
    };
    for (usize i = start; i < text.size(); ++i) {
        const auto c = static_cast<u8>(text[i]);
        if (c == ':') {
            closed = true;
            break;
        }
        if (binhex_space(c)) {
            continue;
        }
        const s8 v = value[c];
        if (v < 0) {
            return fail(ErrorCode::parse, "The BinHex file has a character that is not in its alphabet");
        }
        bits = (bits << 6) | static_cast<u32>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            if (auto ok = put(static_cast<u8>(bits >> count)); !ok) {
                return ok.error();
            }
        }
    }
    if (!closed) {
        return fail(ErrorCode::parse, "The BinHex file has no ':' at the end of its data");
    }
    return out;
}

/// Decodes a BinHex 4.0 file and checks its three CRC values.
Result<BinHexFile> decode_binhex(std::string_view text, u64 limit) {
    const usize start = binhex_start(text);
    if (start >= text.size()) {
        return fail(ErrorCode::parse, "The file is not a BinHex 4.0 file");
    }
    auto bytes = binhex_bytes(text, start, limit);
    if (!bytes) {
        return bytes.error();
    }
    const std::vector<u8>& b = bytes.value();
    if (b.empty() || b[0] == 0 || b[0] > kMaxMacName) {
        return fail(ErrorCode::parse, "The BinHex file has no valid name");
    }
    const usize name_size = b[0];
    const usize header = 1 + name_size + 1 + 4 + 4 + 2 + 4 + 4;
    if (b.size() < header + 2) {
        return fail(ErrorCode::parse, "The BinHex header is cut off");
    }
    const std::span<const u8> all(b);
    if (crc16_xmodem(all.first(header)) != be16(&b[header])) {
        return fail(ErrorCode::parse, "The BinHex header has a wrong CRC");
    }
    BinHexFile out;
    out.name = mac_name(all.subspan(1, name_size));
    const u8* p = &b[1 + name_size + 1];
    out.type = four_cc(p);
    out.creator = four_cc(p + 4);
    out.flags = be16(p + 8);
    const u64 data = be32(p + 10);
    const u64 resource = be32(p + 14);
    const u64 data_start = header + 2;
    const u64 resource_start = data_start + data + 2;
    if (resource_start + resource + 2 > b.size()) {
        return fail(ErrorCode::parse, "The BinHex forks are cut off");
    }
    const auto data_bytes = all.subspan(static_cast<usize>(data_start), static_cast<usize>(data));
    const auto resource_bytes = all.subspan(static_cast<usize>(resource_start), static_cast<usize>(resource));
    if (crc16_xmodem(data_bytes) != be16(&b[static_cast<usize>(data_start + data)]) ||
        crc16_xmodem(resource_bytes) != be16(&b[static_cast<usize>(resource_start + resource)])) {
        return fail(ErrorCode::parse, "A fork of the BinHex file has a wrong CRC");
    }
    out.data.assign(data_bytes.begin(), data_bytes.end());
    out.resource.assign(resource_bytes.begin(), resource_bytes.end());
    return out;
}

/// Copies bytes of a fork that is in memory from an offset.
usize read_memory(std::span<const u8> fork, u64 offset, std::span<u8> out) {
    if (offset >= fork.size()) {
        return 0;
    }
    const usize n = static_cast<usize>(std::min<u64>(out.size(), fork.size() - offset));
    std::memcpy(out.data(), fork.data() + offset, n);
    return n;
}

/// One Macintosh file whose forks are runs of bytes of the archive file (MacBinary, AppleSingle, AppleDouble).
class MacFileArchive final : public Archive {
public:
    /// Keeps the file and the runs of the forks.
    MacFileArchive(std::unique_ptr<RandomFile> file, ArchiveFormat format, ArchiveEntry entry, u64 data_start,
                   u64 resource_start)
        : file_(std::move(file)), data_start_(data_start), resource_start_(resource_start) {
        info_.format = format;
        entries_.push_back(std::move(entry));
        finish_entries();
    }

    /// Reads bytes of a fork from the file.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size()) {
            return fail(ErrorCode::invalid_argument, "The archive has no entry of this index");
        }
        const ArchiveEntry& e = entries_[index];
        const u64 size = fork == ArchiveFork::data ? e.size : e.resource_size;
        const u64 start = fork == ArchiveFork::data ? data_start_ : resource_start_;
        if (offset >= size) {
            return usize{0};
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), size - offset));
        if (auto ok = file_->read(start + offset, out.first(n)); !ok) {
            return ok.error();
        }
        return n;
    }

private:
    std::unique_ptr<RandomFile> file_;
    u64 data_start_;
    u64 resource_start_;
};

/// One Macintosh file whose forks are in memory (BinHex).
class MacMemoryArchive final : public Archive {
public:
    /// Keeps the decoded file.
    explicit MacMemoryArchive(BinHexFile file) : file_(std::move(file)) {
        info_.format = ArchiveFormat::binhex;
        ArchiveEntry e;
        e.path = file_.name;
        e.size = file_.data.size();
        e.resource_size = file_.resource.size();
        e.mac_type = file_.type;
        e.mac_creator = file_.creator;
        e.finder_flags = file_.flags;
        entries_.push_back(std::move(e));
        finish_entries();
    }

    /// Copies bytes of a fork.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size()) {
            return fail(ErrorCode::invalid_argument, "The archive has no entry of this index");
        }
        return read_memory(fork == ArchiveFork::data ? file_.data : file_.resource, offset, out);
    }

private:
    BinHexFile file_;
};

/// Opens a MacBinary file.
Result<std::unique_ptr<Archive>> open_macbinary(std::unique_ptr<RandomFile> file) {
    std::array<u8, kMacBinaryBlock> h{};
    if (auto ok = file->read(0, h); !ok) {
        return ok.error();
    }
    MacBinaryHeader header;
    if (!parse_macbinary(h, file->size(), header)) {
        return fail(ErrorCode::parse, "The file is not a MacBinary file");
    }
    ArchiveEntry e;
    e.path = mac_name(std::span<const u8>(&h[2], h[1]));
    e.size = header.data;
    e.resource_size = header.resource;
    e.mac_type = four_cc(&h[65]);
    e.mac_creator = four_cc(&h[69]);
    e.finder_flags = static_cast<u16>((h[73] << 8) | (header.version >= 2 ? h[101] : 0));
    e.modified = mac_date(be32(&h[95]));
    const u64 resource_start = header.data_start + pad128(header.data);
    return std::unique_ptr<Archive>(std::make_unique<MacFileArchive>(std::move(file), ArchiveFormat::macbinary,
                                                                     std::move(e), header.data_start, resource_start));
}

/// Opens an AppleSingle or AppleDouble file.
Result<std::unique_ptr<Archive>> open_applesingle(std::unique_ptr<RandomFile> file, ArchiveFormat format) {
    std::array<u8, 26> h{};
    if (auto ok = file->read(0, h); !ok) {
        return ok.error();
    }
    const u16 count = be16(&h[24]);
    std::vector<u8> table(usize{count} * 12);
    if (auto ok = file->read(26, table); !ok) {
        return fail(ErrorCode::parse, "The AppleSingle entry table is cut off");
    }
    ArchiveEntry e;
    e.path = base_name(file->path());
    u64 data_start = 0;
    u64 resource_start = 0;
    for (u16 i = 0; i < count; ++i) {
        const u8* t = &table[usize{i} * 12];
        const u32 id = be32(t);
        const u64 offset = be32(t + 4);
        const u64 length = be32(t + 8);
        if (offset + length > file->size()) {
            return fail(ErrorCode::parse, "An AppleSingle entry is outside the file");
        }
        if (id == kAsDataFork) {
            data_start = offset;
            e.size = length;
        } else if (id == kAsResourceFork) {
            resource_start = offset;
            e.resource_size = length;
        } else if (id == kAsRealName && length > 0 && length <= 255) {
            std::vector<u8> name(static_cast<usize>(length));
            if (auto ok = file->read(offset, name); !ok) {
                return ok.error();
            }
            e.path = mac_name(name);
        } else if (id == kAsDates && length >= 8) {
            std::array<u8, 8> d{};
            if (auto ok = file->read(offset, d); !ok) {
                return ok.error();
            }
            const auto modified = static_cast<s32>(be32(&d[4]));
            // 0x80000000 is the "unknown" date.
            if (static_cast<u32>(modified) != 0x80000000U) {
                e.modified = date_from_unix(k2000From1970 + modified);
            }
        } else if (id == kAsFinderInfo && length >= 10) {
            std::array<u8, 10> f{};
            if (auto ok = file->read(offset, f); !ok) {
                return ok.error();
            }
            e.mac_type = four_cc(&f[0]);
            e.mac_creator = four_cc(&f[4]);
            e.finder_flags = be16(&f[8]);
        }
    }
    return std::unique_ptr<Archive>(
        std::make_unique<MacFileArchive>(std::move(file), format, std::move(e), data_start, resource_start));
}

}  // namespace

/// Uses a table of the 256 byte values.
u16 crc16_xmodem(std::span<const u8> bytes, u16 crc) noexcept {
    for (const u8 b : bytes) {
        crc = static_cast<u16>((crc << 8) ^ kCrc16Table[((crc >> 8) ^ b) & 0xFF]);
    }
    return crc;
}

/// Checks the magic numbers of AppleSingle and AppleDouble, the BinHex first line, and the MacBinary header.
ArchiveFormat sniff_mac_archive(std::span<const u8> head, u64 size) {
    if (head.size() >= 26) {
        const u32 magic = be32(head.data());
        const u32 version = be32(head.data() + 4);
        if ((magic == kAppleSingle || magic == kAppleDouble) && (version == 0x00010000 || version == 0x00020000)) {
            return magic == kAppleSingle ? ArchiveFormat::applesingle : ArchiveFormat::appledouble;
        }
    }
    const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());
    if (text.find(kBinHexLine) != std::string_view::npos) {
        return ArchiveFormat::binhex;
    }
    MacBinaryHeader header;
    if (parse_macbinary(head, size, header)) {
        return ArchiveFormat::macbinary;
    }
    return ArchiveFormat::unknown;
}

/// Uses the MacBinary header when it is valid. Old FTP sites also have MacBinary files with other bytes in the unused
/// part of the header or with no padding between the forks; for these, the StuffIt magic numbers at byte 128 and the
/// fixed zero bytes of the header are the check.
bool macbinary_stuffit(std::span<const u8> head, u64 size, u64& start, u64& length) noexcept {
    MacBinaryHeader header;
    if (parse_macbinary(head, size, header)) {
        start = header.data_start;
        length = header.data;
    } else {
        if (head.size() < kMacBinaryBlock || head[0] != 0 || head[1] == 0 || head[1] > kMaxMacName || head[74] != 0 ||
            head[82] != 0) {
            return false;
        }
        start = kMacBinaryBlock;
        length = be32(&head[83]);
    }
    if (length < 22 || start > size || length > size - start || start >= head.size()) {
        return false;
    }
    return sniff_stuffit(head.subspan(static_cast<usize>(start)));
}

/// Opens the file and gives it to the reader of its format.
Result<std::unique_ptr<Archive>> open_mac_archive(const std::filesystem::path& file, ArchiveFormat format,
                                                  const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    switch (format) {
        case ArchiveFormat::macbinary: return open_macbinary(std::move(opened).value());
        case ArchiveFormat::applesingle:
        case ArchiveFormat::appledouble: return open_applesingle(std::move(opened).value(), format);
        case ArchiveFormat::binhex: {
            // BinHex makes 3 bytes of 4 characters; the text can be one third larger than the forks.
            if (opened.value()->size() > options.max_memory_bytes / 3 * 4 + 4096) {
                return fail(ErrorCode::unsupported, "The BinHex file is too large to decode");
            }
            std::string text(static_cast<usize>(opened.value()->size()), '\0');
            if (auto ok = opened.value()->read(0, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size()));
                !ok) {
                return ok.error();
            }
            auto decoded = decode_binhex(text, options.max_memory_bytes);
            if (!decoded) {
                return decoded.error();
            }
            // A StuffIt archive in a BinHex file (.sit.hqx) opens as the archive.
            if (sniff_stuffit(decoded.value().data)) {
                return open_stuffit(std::move(decoded.value().data), options);
            }
            return std::unique_ptr<Archive>(std::make_unique<MacMemoryArchive>(std::move(decoded).value()));
        }
        default: return fail(ErrorCode::parse, "The file is not a Macintosh file format");
    }
}

}  // namespace dc::fs::detail

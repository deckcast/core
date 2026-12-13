// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The block size of ISO 9660 volumes that the reader supports.
constexpr u32 kBlock = 2048;
/// The first volume descriptor is in block 16 of the session.
constexpr u64 kFirstDescriptor = 16;
/// The reader stops after this many volume descriptors without a terminator.
constexpr int kMaxDescriptors = 64;

/// The volume descriptor types.
enum DescriptorType : u8 { kBoot = 0, kPrimary = 1, kSupplementary = 2, kPartition = 3, kTerminator = 255 };

/// The flags of a directory record.
enum RecordFlag : u8 { kHidden = 0x01, kDirectory = 0x02, kMultiExtent = 0x80 };

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U) |
           (static_cast<u32>(p[3]) << 24U);
}

/// Gives a text field with the spaces at the end removed.
std::string trim_text(const u8* p, usize n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Gives a Joliet text field with the spaces at the end removed.
std::string trim_joliet(const u8* p, usize n) {
    std::string s = joliet_to_utf8(std::span<const u8>(p, n & ~static_cast<usize>(1)));
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Removes the ";1" version from a name, and the dot at the end of a name without an extension.
std::string clean_name(std::string name) {
    if (const auto semi = name.rfind(';'); semi != std::string::npos) {
        name.erase(semi);
    }
    if (!name.empty() && name.back() == '.') {
        name.pop_back();
    }
    return name;
}

/// Adds a code point to a UTF-8 text.
void append_utf8(std::string& out, u32 cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3FU)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3FU)));
    }
}

/// The fields of one directory record.
struct Record {
    std::string raw_name;  ///< The name bytes: ISO text, or Joliet UCS-2.
    u64 block{0};
    u64 length{0};
    u8 flags{0};
    DateTime date;
    bool self_or_parent{false};
    std::vector<u8> system_use;  ///< The System Use area after the name (Rock Ridge and other SUSP entries).
};

/// Parses the record at the start of bytes. The caller checks that bytes holds the whole record.
std::optional<Record> parse_record(std::span<const u8> bytes) {
    const usize len = bytes[0];
    if (len < 34 || len > bytes.size()) {
        return std::nullopt;
    }
    const usize name_len = bytes[32];
    if (33 + name_len > len) {
        return std::nullopt;
    }
    Record r;
    r.block = static_cast<u64>(le32(&bytes[2])) + bytes[1];
    r.length = le32(&bytes[10]);
    r.flags = bytes[25];
    r.date = parse_record_date(std::span<const u8, 7>(&bytes[18], 7));
    r.self_or_parent = name_len == 1 && (bytes[33] == 0 || bytes[33] == 1);
    r.raw_name.assign(reinterpret_cast<const char*>(&bytes[33]), name_len);
    // A pad byte follows a name of even length, so that the System Use area starts at an even offset.
    const usize system_use = 33 + name_len + (name_len % 2 == 0 ? 1 : 0);
    if (system_use < len) {
        r.system_use.assign(bytes.begin() + static_cast<std::ptrdiff_t>(system_use),
                            bytes.begin() + static_cast<std::ptrdiff_t>(len));
    }
    return r;
}

/// Gives the entry of a record with the name in UTF-8.
Entry to_entry(const Record& r, bool joliet) {
    Entry e;
    if (joliet) {
        const auto* p = reinterpret_cast<const u8*>(r.raw_name.data());
        e.name = clean_name(joliet_to_utf8(std::span<const u8>(p, r.raw_name.size())));
    } else {
        e.name = clean_name(r.raw_name);
    }
    e.folder = (r.flags & kDirectory) != 0;
    e.hidden = (r.flags & kHidden) != 0;
    e.size = r.length;
    e.modified = r.date;
    e.extents.push_back({r.block, r.length});
    return e;
}

/// Reads two text digits. Gives -1 for a character that is not a digit.
int digits(const u8* p, int n) noexcept {
    int v = 0;
    for (int i = 0; i < n; ++i) {
        if (p[i] < '0' || p[i] > '9') {
            return -1;
        }
        v = v * 10 + (p[i] - '0');
    }
    return v;
}

}  // namespace

/// Reads year since 1900, month, day, hour, minute, second and the offset in 15-minute units.
DateTime parse_record_date(std::span<const u8, 7> b) noexcept {
    DateTime d;
    if (b[1] == 0 || b[1] > 12 || b[2] == 0 || b[2] > 31) {
        return d;
    }
    d.year = 1900 + b[0];
    d.month = b[1];
    d.day = b[2];
    d.hour = std::min<int>(b[3], 23);
    d.minute = std::min<int>(b[4], 59);
    d.second = std::min<int>(b[5], 59);
    d.utc_offset_min = static_cast<int>(static_cast<s8>(b[6])) * 15;
    return d;
}

/// Reads "YYYYMMDDHHMMSScc" and the offset in 15-minute units. Year 0 means that the date is not set.
DateTime parse_volume_date(std::span<const u8, 17> b) noexcept {
    DateTime d;
    const int year = digits(&b[0], 4);
    const int month = digits(&b[4], 2);
    const int day = digits(&b[6], 2);
    if (year <= 0 || month < 1 || month > 12 || day < 1 || day > 31) {
        return d;
    }
    d.year = year;
    d.month = month;
    d.day = day;
    d.hour = std::clamp(digits(&b[8], 2), 0, 23);
    d.minute = std::clamp(digits(&b[10], 2), 0, 59);
    d.second = std::clamp(digits(&b[12], 2), 0, 59);
    d.utc_offset_min = static_cast<int>(static_cast<s8>(b[16])) * 15;
    return d;
}

/// Joins surrogate pairs. A lone surrogate becomes U+FFFD.
std::string joliet_to_utf8(std::span<const u8> bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (usize i = 0; i + 1 < bytes.size(); i += 2) {
        u32 cp = (static_cast<u32>(bytes[i]) << 8U) | bytes[i + 1];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < bytes.size()) {
            const u32 low = (static_cast<u32>(bytes[i + 2]) << 8U) | bytes[i + 3];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10U) + (low - 0xDC00);
                i += 2;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        append_utf8(out, cp);
    }
    return out;
}

/// Reads block 16 of the session and compares the standard identifier.
bool has_iso9660(BlockSource& source, u64 session_start) {
    if (source.block_size() != kBlock || source.block_count() <= session_start + kFirstDescriptor) {
        return false;
    }
    std::array<u8, kBlock> block{};
    if (!source.read(session_start + kFirstDescriptor, 1, block).ok()) {
        return false;
    }
    return std::memcmp(&block[1], "CD001", 5) == 0;
}

/// Keeps the source and the options.
IsoVolume::IsoVolume(BlockSource& source, IsoOptions options) noexcept : source_(&source), options_(options) {}

/// Reads the volume descriptors until the terminator, and takes the root from the primary or the Joliet descriptor.
Result<IsoVolume> open_iso9660(BlockSource& source, const IsoOptions& options) {
    if (source.block_size() != kBlock) {
        return Error{ErrorCode::unsupported, "ISO 9660 needs 2048-byte blocks."};
    }
    IsoVolume volume(source, options);
    std::array<u8, kBlock> block{};
    std::optional<std::array<u8, 34>> primary_root;
    std::optional<std::array<u8, 34>> joliet_root;
    std::string joliet_label;
    // The identifiers of the Joliet descriptor: system, volume set, publisher, preparer, application, copyright,
    // abstract and bibliographic file.
    std::array<std::string, 8> joliet_text;
    for (int i = 0; i < kMaxDescriptors; ++i) {
        const u64 at = options.session_start + kFirstDescriptor + static_cast<u64>(i);
        if (at >= source.block_count()) {
            break;
        }
        if (auto ok = source.read(at, 1, block); !ok.ok()) {
            return ok.error();
        }
        if (std::memcmp(&block[1], "CD001", 5) != 0) {
            break;
        }
        const u8 type = block[0];
        if (type == kTerminator) {
            break;
        }
        if (type == kPrimary && !primary_root) {
            auto& info = volume.info_;
            info.system = trim_text(&block[8], 32);
            info.label = trim_text(&block[40], 32);
            info.block_count = le32(&block[80]);
            info.block_size = le16(&block[128]);
            info.volume_set = trim_text(&block[190], 128);
            info.publisher = trim_text(&block[318], 128);
            info.preparer = trim_text(&block[446], 128);
            info.application = trim_text(&block[574], 128);
            info.copyright_file = trim_text(&block[702], 37);
            info.abstract_file = trim_text(&block[739], 37);
            info.bibliographic_file = trim_text(&block[776], 37);
            info.created = parse_volume_date(std::span<const u8, 17>(&block[813], 17));
            info.modified = parse_volume_date(std::span<const u8, 17>(&block[830], 17));
            info.expires = parse_volume_date(std::span<const u8, 17>(&block[847], 17));
            info.effective = parse_volume_date(std::span<const u8, 17>(&block[864], 17));
            primary_root.emplace();
            std::memcpy(primary_root->data(), &block[156], 34);
        } else if (type == kSupplementary && !joliet_root && block[88] == '%' && block[89] == '/') {
            int level = 0;
            switch (block[90]) {
                case '@': level = 1; break;
                case 'C': level = 2; break;
                case 'E': level = 3; break;
                default: break;
            }
            if (level != 0) {
                volume.info_.joliet_level = level;
                joliet_label = trim_joliet(&block[40], 32);
                joliet_text = {trim_joliet(&block[8], 32),    trim_joliet(&block[190], 128),
                               trim_joliet(&block[318], 128), trim_joliet(&block[446], 128),
                               trim_joliet(&block[574], 128), trim_joliet(&block[702], 37),
                               trim_joliet(&block[739], 37),  trim_joliet(&block[776], 37)};
                joliet_root.emplace();
                std::memcpy(joliet_root->data(), &block[156], 34);
            }
        }
    }
    if (!primary_root) {
        return Error{ErrorCode::parse, "The source has no ISO 9660 primary volume descriptor."};
    }
    if (volume.info_.block_size != kBlock) {
        return Error{ErrorCode::unsupported, "The volume uses " + std::to_string(volume.info_.block_size) +
                                                 "-byte blocks. The reader supports 2048-byte blocks only."};
    }
    // Rock Ridge: the "." record of the primary root folder starts its System Use area with an SP entry (SUSP).
    bool rock_ridge = false;
    if (options.prefer_rock_ridge) {
        const auto primary = parse_record(*primary_root);
        if (primary && primary->block < source.block_count()) {
            if (auto ok = source.read(primary->block, 1, block); !ok.ok()) {
                return ok.error();
            }
            const auto self = parse_record(std::span<const u8>(block.data(), block.size()));
            if (self && self->system_use.size() >= 7 && self->system_use[0] == 'S' && self->system_use[1] == 'P' &&
                self->system_use[4] == 0xBE && self->system_use[5] == 0xEF) {
                rock_ridge = true;
                volume.susp_skip_ = self->system_use[6];
            }
        }
    }
    const bool use_joliet = !rock_ridge && options.prefer_joliet && joliet_root.has_value();
    const auto& root_bytes = use_joliet ? *joliet_root : *primary_root;
    const auto root = parse_record(root_bytes);
    if (!root || (root->flags & kDirectory) == 0) {
        return Error{ErrorCode::parse, "The root folder record is not valid."};
    }
    volume.info_.joliet = use_joliet;
    volume.info_.rock_ridge = rock_ridge;
    if (use_joliet) {
        auto& info = volume.info_;
        if (!joliet_label.empty()) {
            info.label = joliet_label;
        }
        // The Joliet identifiers keep the case and the characters that ISO 9660 cannot hold.
        std::array<std::string*, 8> fields{&info.system,        &info.volume_set,        &info.publisher,
                                           &info.preparer,      &info.application,       &info.copyright_file,
                                           &info.abstract_file, &info.bibliographic_file};
        for (usize i = 0; i < fields.size(); ++i) {
            if (!joliet_text[i].empty()) {
                *fields[i] = joliet_text[i];
            }
        }
    }
    volume.root_ = to_entry(*root, false);
    volume.root_.name.clear();
    volume.root_.folder = true;
    return volume;
}

/// Reads the records of the folder, skips "." and "..", and joins the extents of multi-extent files.
Result<std::vector<Entry>> IsoVolume::list(const Entry& folder) {
    damaged_ = false;
    if (!folder.folder || folder.extents.empty()) {
        return Error{ErrorCode::invalid_argument, "The entry is not a folder."};
    }
    const Extent extent = folder.extents.front();
    const u64 bytes = std::min(extent.length, options_.limits.max_folder_bytes);
    if (bytes < extent.length) {
        damaged_ = true;
    }
    const u64 blocks = (bytes + kBlock - 1) / kBlock;
    if (extent.block >= source_->block_count() || blocks > source_->block_count() - extent.block) {
        return Error{ErrorCode::parse, "The folder is past the end of the source."};
    }
    std::vector<u8> data(static_cast<usize>(blocks) * kBlock);
    if (auto ok = source_->read(extent.block, static_cast<u32>(blocks), data); !ok.ok()) {
        return ok.error();
    }
    std::vector<Entry> entries;
    bool continues = false;  // The previous record had the multi-extent flag.
    usize pos = 0;
    while (pos < bytes) {
        const usize in_block = pos % kBlock;
        const u8 len = data[pos];
        if (len == 0) {
            // The rest of the block is padding: records do not cross a block edge.
            pos += kBlock - in_block;
            continue;
        }
        if (in_block + len > kBlock || pos + len > data.size()) {
            damaged_ = true;
            break;
        }
        const auto record = parse_record(std::span<const u8>(&data[pos], len));
        pos += len;
        if (!record) {
            damaged_ = true;
            break;
        }
        if (record->self_or_parent) {
            continue;
        }
        Entry entry = to_entry(*record, info_.joliet);
        if (info_.rock_ridge) {
            const auto area = std::span<const u8>(record->system_use);
            auto keep = apply_rock_ridge(area.subspan(std::min(susp_skip_, area.size())), entry);
            if (!keep.ok()) {
                damaged_ = true;  // The entry keeps its ISO 9660 name.
            } else if (!keep.value()) {
                continues = false;
                continue;
            }
        }
        if (continues && !entries.empty() && entries.back().name == entry.name) {
            entries.back().extents.push_back(entry.extents.front());
            entries.back().size += entry.size;
        } else {
            if (entries.size() >= options_.limits.max_entries) {
                damaged_ = true;
                break;
            }
            entries.push_back(std::move(entry));
        }
        continues = (record->flags & kMultiExtent) != 0;
    }
    return entries;
}

/// Reads the SUSP entries of an area and of its continuation areas (CE), at most 16 of them.
Result<bool> IsoVolume::apply_rock_ridge(std::span<const u8> system_use, Entry& entry) {
    constexpr int kMaxContinuations = 16;
    std::string name;
    bool has_name = false;
    std::string link;
    bool link_continues = false;  // The last link component goes on in the next component.
    bool keep = true;
    std::optional<u64> moved;  // CL: the block of a folder that Rock Ridge moved away.
    std::vector<u8> more;
    std::span<const u8> area = system_use;
    for (int hop = 0;; ++hop) {
        std::optional<std::array<u64, 3>> next;  // CE: block, offset and length.
        usize pos = 0;
        while (pos + 4 <= area.size()) {
            const u8* e = &area[pos];
            const usize len = e[2];
            if (len < 4 || pos + len > area.size()) {
                break;
            }
            const char a = static_cast<char>(e[0]);
            const char b = static_cast<char>(e[1]);
            if (a == 'S' && b == 'T') {
                break;
            }
            if (a == 'C' && b == 'E' && len >= 28) {
                next = std::array<u64, 3>{le32(e + 4), le32(e + 12), le32(e + 20)};
            } else if (a == 'N' && b == 'M' && len >= 5 && (e[4] & 0x06U) == 0) {
                name.append(reinterpret_cast<const char*>(e + 5), len - 5);
                has_name = true;
            } else if (a == 'P' && b == 'X' && len >= 12) {
                entry.mode = le32(e + 4);
            } else if (a == 'S' && b == 'L' && len >= 5) {
                for (usize q = 5; q + 2 <= len;) {
                    const u8 flags = e[q];
                    const usize n = e[q + 1];
                    if (q + 2 + n > len) {
                        break;
                    }
                    std::string part;
                    if ((flags & 0x08U) != 0) {
                        // The root: "/" at the start, and an empty component ("a//b") in the middle.
                        link += '/';
                    } else {
                        part = (flags & 0x02U) != 0   ? std::string(".")
                               : (flags & 0x04U) != 0 ? std::string("..")
                                                      : std::string(reinterpret_cast<const char*>(e + q + 2), n);
                        if (!link.empty() && !link_continues && link != "/") {
                            link += '/';
                        }
                        link += part;
                    }
                    link_continues = (flags & 0x01U) != 0;
                    q += 2 + n;
                }
            } else if (a == 'T' && b == 'F' && len >= 5) {
                // The dates follow in the order of the flag bits: creation (bit 0), modification (bit 1), ...
                const u8 flags = e[4];
                const usize size = (flags & 0x80U) != 0 ? 17 : 7;
                const usize at = 5 + ((flags & 0x01U) != 0 ? size : 0);
                if ((flags & 0x02U) != 0 && at + size <= len) {
                    entry.modified = size == 17 ? parse_volume_date(std::span<const u8, 17>(e + at, 17))
                                                : parse_record_date(std::span<const u8, 7>(e + at, 7));
                }
            } else if (a == 'C' && b == 'L' && len >= 12) {
                moved = le32(e + 4);
            } else if (a == 'R' && b == 'E') {
                keep = false;
            }
            pos += len;
        }
        if (!next || hop + 1 >= kMaxContinuations) {
            break;
        }
        const auto [block, offset, length] = *next;
        if (offset >= kBlock || length > kBlock - offset || block >= source_->block_count()) {
            return Error{ErrorCode::parse, "A Rock Ridge continuation area is outside the volume."};
        }
        more.assign(static_cast<usize>(length), 0);
        if (auto ok = source_->read_bytes(block * kBlock + offset, more); !ok.ok()) {
            return ok.error();
        }
        area = more;
    }
    if (has_name && !name.empty()) {
        entry.name = std::move(name);
    }
    if (!link.empty()) {
        entry.link = std::move(link);
    }
    if (moved) {
        // The moved folder: its "." record gives the size of its records.
        if (*moved >= source_->block_count()) {
            return Error{ErrorCode::parse, "A moved Rock Ridge folder is outside the volume."};
        }
        std::array<u8, kBlock> first{};
        if (auto ok = source_->read(*moved, 1, first); !ok.ok()) {
            return ok.error();
        }
        const auto self = parse_record(std::span<const u8>(first.data(), first.size()));
        if (!self) {
            return Error{ErrorCode::parse, "A moved Rock Ridge folder has no \".\" record."};
        }
        entry.folder = true;
        entry.size = self->length;
        entry.extents = {{*moved, self->length}};
    }
    return keep;
}

/// Lists each folder of the path and finds the next name in it.
Result<Entry> IsoVolume::find(std::string_view path) {
    Entry current = root_;
    int depth = 0;
    usize start = 0;
    while (start < path.size()) {
        const usize slash = path.find('/', start);
        const std::string_view part = path.substr(start, slash == std::string_view::npos ? path.npos : slash - start);
        start = slash == std::string_view::npos ? path.size() : slash + 1;
        if (part.empty()) {
            continue;
        }
        if (!current.folder) {
            return Error{ErrorCode::not_found, std::string(part) + " is below a file."};
        }
        if (++depth > options_.limits.max_depth) {
            return Error{ErrorCode::invalid_argument, "The path is deeper than the limit."};
        }
        auto entries = list(current);
        if (!entries.ok()) {
            return entries.error();
        }
        const auto& items = entries.value();
        const auto it = std::find_if(items.begin(), items.end(), [&](const Entry& e) { return e.name == part; });
        if (it == items.end()) {
            return Error{ErrorCode::not_found, "No entry \"" + std::string(part) + "\"."};
        }
        current = *it;
    }
    return current;
}

/// Finds the extent that holds the offset, then reads from each extent until out is full or the file ends.
Result<usize> IsoVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    usize done = 0;
    u64 base = 0;  // The file offset of the start of the extent.
    for (const auto& extent : file.extents) {
        if (done == out.size()) {
            break;
        }
        const u64 end = base + extent.length;
        const u64 at = offset + done;
        if (at < end) {
            const u64 inner = at - base;
            const auto n = static_cast<usize>(std::min<u64>(out.size() - done, extent.length - inner));
            if (auto ok = source_->read_bytes(extent.block * kBlock + inner, out.subspan(done, n)); !ok.ok()) {
                return ok.error();
            }
            done += n;
        }
        base = end;
    }
    return done;
}

/// Walks with a stack of folders. A set of folder blocks stops loops.
Result<void> IsoVolume::walk(const std::function<bool(const std::string&, const Entry&)>& visit) {
    struct Pending {
        std::string path;
        Entry folder;
        int depth;
    };
    std::vector<Pending> stack{{"", root_, 0}};
    std::set<u64> seen{root_.extents.front().block};
    while (!stack.empty()) {
        Pending p = std::move(stack.back());
        stack.pop_back();
        auto entries = list(p.folder);
        if (!entries.ok()) {
            return entries.error();
        }
        // Push the subfolders in reverse order, so that the walk visits them in the order of the folder.
        std::vector<Pending> next;
        for (const auto& e : entries.value()) {
            const std::string path = p.path + "/" + e.name;
            if (!visit(path, e)) {
                return {};
            }
            if (e.folder && p.depth + 1 < options_.limits.max_depth && !e.extents.empty() &&
                seen.insert(e.extents.front().block).second) {
                next.push_back({path, e, p.depth + 1});
            }
        }
        for (auto it = next.rbegin(); it != next.rend(); ++it) {
            stack.push_back(std::move(*it));
        }
    }
    return {};
}

}  // namespace dc::fs

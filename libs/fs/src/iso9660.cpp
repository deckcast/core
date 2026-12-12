// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The block size of ISO 9660 volumes that the reader supports.
constexpr std::uint32_t kBlock = 2048;
/// The first volume descriptor is in block 16 of the session.
constexpr std::uint64_t kFirstDescriptor = 16;
/// The reader stops after this many volume descriptors without a terminator.
constexpr int kMaxDescriptors = 64;

/// The volume descriptor types.
enum DescriptorType : std::uint8_t { kBoot = 0, kPrimary = 1, kSupplementary = 2, kPartition = 3, kTerminator = 255 };

/// The flags of a directory record.
enum RecordFlag : std::uint8_t { kHidden = 0x01, kDirectory = 0x02, kMultiExtent = 0x80 };

/// Reads a little-endian 16-bit value.
std::uint32_t le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8U);
}

/// Reads a little-endian 32-bit value.
std::uint32_t le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8U) |
           (static_cast<std::uint32_t>(p[2]) << 16U) | (static_cast<std::uint32_t>(p[3]) << 24U);
}

/// Gives a text field with the spaces at the end removed.
std::string trim_text(const std::uint8_t* p, std::size_t n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Gives a Joliet text field with the spaces at the end removed.
std::string trim_joliet(const std::uint8_t* p, std::size_t n) {
    std::string s = joliet_to_utf8(std::span<const std::uint8_t>(p, n & ~static_cast<std::size_t>(1)));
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
void append_utf8(std::string& out, std::uint32_t cp) {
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
    std::uint64_t block{0};
    std::uint64_t length{0};
    std::uint8_t flags{0};
    DateTime date;
    bool self_or_parent{false};
};

/// Parses the record at the start of bytes. The caller checks that bytes holds the whole record.
std::optional<Record> parse_record(std::span<const std::uint8_t> bytes) {
    const std::size_t len = bytes[0];
    if (len < 34 || len > bytes.size()) {
        return std::nullopt;
    }
    const std::size_t name_len = bytes[32];
    if (33 + name_len > len) {
        return std::nullopt;
    }
    Record r;
    r.block = static_cast<std::uint64_t>(le32(&bytes[2])) + bytes[1];
    r.length = le32(&bytes[10]);
    r.flags = bytes[25];
    r.date = parse_record_date(std::span<const std::uint8_t, 7>(&bytes[18], 7));
    r.self_or_parent = name_len == 1 && (bytes[33] == 0 || bytes[33] == 1);
    r.raw_name.assign(reinterpret_cast<const char*>(&bytes[33]), name_len);
    return r;
}

/// Gives the entry of a record with the name in UTF-8.
Entry to_entry(const Record& r, bool joliet) {
    Entry e;
    if (joliet) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(r.raw_name.data());
        e.name = clean_name(joliet_to_utf8(std::span<const std::uint8_t>(p, r.raw_name.size())));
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
int digits(const std::uint8_t* p, int n) noexcept {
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
DateTime parse_record_date(std::span<const std::uint8_t, 7> b) noexcept {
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
    d.utc_offset_min = static_cast<int>(static_cast<std::int8_t>(b[6])) * 15;
    return d;
}

/// Reads "YYYYMMDDHHMMSScc" and the offset in 15-minute units. Year 0 means that the date is not set.
DateTime parse_volume_date(std::span<const std::uint8_t, 17> b) noexcept {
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
    d.utc_offset_min = static_cast<int>(static_cast<std::int8_t>(b[16])) * 15;
    return d;
}

/// Joins surrogate pairs. A lone surrogate becomes U+FFFD.
std::string joliet_to_utf8(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        std::uint32_t cp = (static_cast<std::uint32_t>(bytes[i]) << 8U) | bytes[i + 1];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < bytes.size()) {
            const std::uint32_t low = (static_cast<std::uint32_t>(bytes[i + 2]) << 8U) | bytes[i + 3];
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
bool has_iso9660(BlockSource& source, std::uint64_t session_start) {
    if (source.block_size() != kBlock || source.block_count() <= session_start + kFirstDescriptor) {
        return false;
    }
    std::array<std::uint8_t, kBlock> block{};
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
    std::array<std::uint8_t, kBlock> block{};
    std::optional<std::array<std::uint8_t, 34>> primary_root;
    std::optional<std::array<std::uint8_t, 34>> joliet_root;
    std::string joliet_label;
    // The identifiers of the Joliet descriptor: system, volume set, publisher, preparer, application, copyright,
    // abstract and bibliographic file.
    std::array<std::string, 8> joliet_text;
    for (int i = 0; i < kMaxDescriptors; ++i) {
        const std::uint64_t at = options.session_start + kFirstDescriptor + static_cast<std::uint64_t>(i);
        if (at >= source.block_count()) {
            break;
        }
        if (auto ok = source.read(at, 1, block); !ok.ok()) {
            return ok.error();
        }
        if (std::memcmp(&block[1], "CD001", 5) != 0) {
            break;
        }
        const std::uint8_t type = block[0];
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
            info.created = parse_volume_date(std::span<const std::uint8_t, 17>(&block[813], 17));
            info.modified = parse_volume_date(std::span<const std::uint8_t, 17>(&block[830], 17));
            info.expires = parse_volume_date(std::span<const std::uint8_t, 17>(&block[847], 17));
            info.effective = parse_volume_date(std::span<const std::uint8_t, 17>(&block[864], 17));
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
    const bool use_joliet = options.prefer_joliet && joliet_root.has_value();
    const auto& root_bytes = use_joliet ? *joliet_root : *primary_root;
    const auto root = parse_record(root_bytes);
    if (!root || (root->flags & kDirectory) == 0) {
        return Error{ErrorCode::parse, "The root folder record is not valid."};
    }
    volume.info_.joliet = use_joliet;
    if (use_joliet) {
        auto& info = volume.info_;
        if (!joliet_label.empty()) {
            info.label = joliet_label;
        }
        // The Joliet identifiers keep the case and the characters that ISO 9660 cannot hold.
        std::array<std::string*, 8> fields{&info.system,        &info.volume_set,        &info.publisher,
                                           &info.preparer,      &info.application,       &info.copyright_file,
                                           &info.abstract_file, &info.bibliographic_file};
        for (std::size_t i = 0; i < fields.size(); ++i) {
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
    const std::uint64_t bytes = std::min(extent.length, options_.limits.max_folder_bytes);
    if (bytes < extent.length) {
        damaged_ = true;
    }
    const std::uint64_t blocks = (bytes + kBlock - 1) / kBlock;
    if (extent.block >= source_->block_count() || blocks > source_->block_count() - extent.block) {
        return Error{ErrorCode::parse, "The folder is past the end of the source."};
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(blocks) * kBlock);
    if (auto ok = source_->read(extent.block, static_cast<std::uint32_t>(blocks), data); !ok.ok()) {
        return ok.error();
    }
    std::vector<Entry> entries;
    bool continues = false;  // The previous record had the multi-extent flag.
    std::size_t pos = 0;
    while (pos < bytes) {
        const std::size_t in_block = pos % kBlock;
        const std::uint8_t len = data[pos];
        if (len == 0) {
            // The rest of the block is padding: records do not cross a block edge.
            pos += kBlock - in_block;
            continue;
        }
        if (in_block + len > kBlock || pos + len > data.size()) {
            damaged_ = true;
            break;
        }
        const auto record = parse_record(std::span<const std::uint8_t>(&data[pos], len));
        pos += len;
        if (!record) {
            damaged_ = true;
            break;
        }
        if (record->self_or_parent) {
            continue;
        }
        Entry entry = to_entry(*record, info_.joliet);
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

/// Lists each folder of the path and finds the next name in it.
Result<Entry> IsoVolume::find(std::string_view path) {
    Entry current = root_;
    int depth = 0;
    std::size_t start = 0;
    while (start < path.size()) {
        const std::size_t slash = path.find('/', start);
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
Result<std::size_t> IsoVolume::read(const Entry& file, std::uint64_t offset, std::span<std::uint8_t> out) {
    std::size_t done = 0;
    std::uint64_t base = 0;  // The file offset of the start of the extent.
    for (const auto& extent : file.extents) {
        if (done == out.size()) {
            break;
        }
        const std::uint64_t end = base + extent.length;
        const std::uint64_t at = offset + done;
        if (at < end) {
            const std::uint64_t inner = at - base;
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(out.size() - done, extent.length - inner));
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
    std::set<std::uint64_t> seen{root_.extents.front().block};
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

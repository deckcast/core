// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso_builder.hpp>

#include "checksum.hpp"
#include "el_torito.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"
#include "udf_descriptors.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <utility>

namespace dc::fs {

using detail::crc16_ccitt;
using detail::next_code_point;
using detail::put_be16;
using detail::put_be32;
using detail::put_le16;
using detail::put_le32;
using detail::utf8_to_utf16;

namespace {

/// Tells if identifier a sorts before identifier b, byte by byte, as the path table and the folders need. A plain
/// loop: GCC 13 at -O3 gives a false stringop-overread warning for std::vector operator< on bytes.
bool id_less(const std::vector<u8>& a, const std::vector<u8>& b) noexcept {
    const usize n = std::min(a.size(), b.size());
    for (usize i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return a[i] < b[i];
        }
    }
    return a.size() < b.size();
}

/// The block size of ISO 9660.
constexpr u32 kBlock = 2048;
/// The first volume descriptor is in block 16 of the session.
constexpr u64 kFirstDescriptor = 16;
/// The largest Joliet name, in UTF-16 units.
constexpr usize kJolietMax = 64;
/// The number of blocks that the builder writes in one call to the sink when it copies file data.
constexpr u32 kChunkBlocks = 64;

/// The flags of a directory record.
enum RecordFlag : u8 { kHidden = 0x01, kDirectory = 0x02, kMultiExtent = 0x80 };
/// The size of the XA system use field of a directory record.
constexpr usize kXaBytes = 14;
/// The XA attributes of a folder: a directory, a Mode 2 Form 1 file, read and execute for the owner, the group and
/// the system.
constexpr u32 kXaFolder = 0x8D55;
/// The XA attributes of a file: as a folder, without the directory bit.
constexpr u32 kXaFile = 0x0D55;
/// The XA attributes of a Mode 2 Form 2 file.
constexpr u32 kXaForm2File = 0x1555;

/// Writes a 16-bit value in both byte orders: little-endian, then big-endian.
void put_both16(u8* p, u32 v) noexcept {
    put_le16(p, v);
    put_be16(p + 2, v);
}

/// Writes a 32-bit value in both byte orders: little-endian, then big-endian.
void put_both32(u8* p, u32 v) noexcept {
    put_le32(p, v);
    put_be32(p + 4, v);
}

/// Gives the offset from UTC in 15-minute units, as ISO 9660 keeps it.
u8 offset_units(const DateTime& d) noexcept {
    const s32 units = std::clamp(d.utc_offset_min / 15, -48, 52);
    return static_cast<u8>(static_cast<s8>(units));
}

/// Writes the 7-byte date of a directory record. A date that is not set, or that the format cannot hold, is zeros.
void put_record_date(u8* p, const DateTime& d) noexcept {
    std::memset(p, 0, 7);
    if (!d.valid() || d.year < 1900 || d.year > 2155) {
        return;
    }
    p[0] = static_cast<u8>(d.year - 1900);
    p[1] = static_cast<u8>(d.month);
    p[2] = static_cast<u8>(d.day);
    p[3] = static_cast<u8>(d.hour);
    p[4] = static_cast<u8>(d.minute);
    p[5] = static_cast<u8>(d.second);
    p[6] = offset_units(d);
}

/// Writes the 17-byte date of a volume descriptor: "YYYYMMDDHHMMSScc" and the offset. A date that is not set is
/// "0000000000000000" and offset 0.
void put_volume_date(u8* p, const DateTime& d) noexcept {
    std::memset(p, '0', 16);
    p[16] = 0;
    if (!d.valid() || d.year < 1 || d.year > 9999) {
        return;
    }
    const std::array<std::pair<s32, s32>, 6> parts{
        {{d.year, 4}, {d.month, 2}, {d.day, 2}, {d.hour, 2}, {d.minute, 2}, {d.second, 2}}};
    usize at = 0;
    for (const auto& [value, width] : parts) {
        s32 v = value;
        for (s32 i = width - 1; i >= 0; --i) {
            p[at + static_cast<usize>(i)] = static_cast<u8>('0' + v % 10);
            v /= 10;
        }
        at += static_cast<usize>(width);
    }
    p[16] = offset_units(d);
}

/// Changes a text into ISO 9660 characters: upper case, and '_' for each character that the set does not have.
/// The d-characters are A to Z, 0 to 9 and '_'. The a-characters add the space and !"%&'()*+,-./:;<=>?.
std::string to_iso_chars(std::string_view s, bool a_chars) {
    static constexpr std::string_view kExtra = " !\"%&'()*+,-./:;<=>?";
    std::string out;
    usize i = 0;
    while (i < s.size()) {
        const u32 cp = next_code_point(s, i);
        char c = '_';
        if (cp >= 'a' && cp <= 'z') {
            c = static_cast<char>(cp - 'a' + 'A');
        } else if ((cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') || cp == '_') {
            c = static_cast<char>(cp);
        } else if (a_chars && cp < 0x80 && kExtra.find(static_cast<char>(cp)) != std::string_view::npos) {
            c = static_cast<char>(cp);
        }
        out.push_back(c);
    }
    return out;
}

/// Writes an ISO 9660 text field, padded with spaces.
void put_text(u8* p, usize n, std::string_view text, bool a_chars) {
    std::memset(p, ' ', n);
    const std::string t = to_iso_chars(text, a_chars);
    std::memcpy(p, t.data(), std::min(n, t.size()));
}

/// Writes a Joliet text field in UCS-2 big-endian, padded with UCS-2 spaces. An odd last byte is 0.
void put_joliet_text(u8* p, usize n, std::string_view text) {
    for (usize i = 0; i + 1 < n; i += 2) {
        p[i] = 0x00;
        p[i + 1] = 0x20;
    }
    if (n % 2 != 0) {
        p[n - 1] = 0;
    }
    const std::u16string t = utf8_to_utf16(text);
    for (usize i = 0; i < t.size() && 2 * i + 1 < n; ++i) {
        put_be16(p + 2 * i, t[i]);
    }
}

/// Changes a name into a Joliet name: the characters * / : ; ? and \ become '_', and the name has at most 64
/// UTF-16 units.
std::u16string joliet_name(std::string_view name) {
    std::u16string n = utf8_to_utf16(name);
    for (auto& c : n) {
        if (c < 0x20 || c == u'*' || c == u'/' || c == u':' || c == u';' || c == u'?' || c == u'\\') {
            c = u'_';
        }
    }
    if (n.size() > kJolietMax) {
        // Keep the extension when it is short.
        const auto dot = n.rfind(u'.');
        if (dot != std::u16string::npos && n.size() - dot <= 16) {
            const std::u16string ext = n.substr(dot);
            n = n.substr(0, kJolietMax - ext.size()) + ext;
        } else {
            n.resize(kJolietMax);
        }
        // Do not end on the first half of a surrogate pair.
        if (!n.empty() && n.back() >= 0xD800 && n.back() <= 0xDBFF) {
            n.pop_back();
        }
    }
    return n;
}

/// Gives a name that is not in the set, by putting "~N" at the end of the base: "PHOTO~1.JPG". The base gets shorter
/// so that the name has at most max_len units.
template <typename Str>
Str unique_name(const Str& name, std::set<Str>& used, usize max_len, bool folder) {
    if (used.insert(name).second) {
        return name;
    }
    using Ch = typename Str::value_type;
    const auto dot = folder ? Str::npos : name.rfind(static_cast<Ch>('.'));
    const Str base = dot == Str::npos ? name : name.substr(0, dot);
    const Str ext = dot == Str::npos ? Str() : name.substr(dot);
    for (u32 n = 1;; ++n) {
        const std::string tag = "~" + std::to_string(n);
        Str suffix(tag.begin(), tag.end());
        const usize room = max_len > suffix.size() + ext.size() ? max_len - suffix.size() - ext.size() : 0;
        Str candidate = base.substr(0, std::min(room, base.size())) + suffix + ext;
        if (used.insert(candidate).second) {
            return candidate;
        }
    }
}

/// The layout of one folder in one tree.
struct DirLayout {
    usize node{0};                     ///< The folder.
    usize parent_dir{0};               ///< The index of the parent in the directory list. The root is its own parent.
    std::vector<usize> order;          ///< The entries in the order of the records.
    std::vector<std::vector<u8>> ids;  ///< The file identifier of each entry, in the bytes of the tree.
    u64 block{0};                      ///< The first block of the folder, from the session start.
    u64 bytes{0};                      ///< The size of the folder records, a multiple of the block size.
};

/// Gives the length of a directory record with a file identifier of n bytes, and with the 14-byte XA system use
/// field when xa is true.
usize record_length(usize n, bool xa = false) noexcept {
    return 33 + n + (n % 2 == 0 ? 1 : 0) + (xa ? kXaBytes : 0);
}

/// Gives the number of blocks for a number of bytes.
u64 blocks_for(u64 bytes) noexcept {
    return (bytes + kBlock - 1) / kBlock;
}

}  // namespace

/// Opens the file at the first read, and reads from the offset that the builder asks for.
FileReader file_reader(const std::filesystem::path& file) {
    auto stream = std::make_shared<std::ifstream>();
    return [stream, file](u64 offset, std::span<u8> out) -> Result<void> {
        if (!stream->is_open()) {
            stream->open(file, std::ios::binary);
            if (!*stream) {
                return Error{ErrorCode::io, "Cannot read " + file.string() + "."};
            }
        }
        stream->seekg(static_cast<std::streamoff>(offset));
        stream->read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (static_cast<usize>(stream->gcount()) != out.size()) {
            return Error{ErrorCode::io, file.string() + " is shorter than its size."};
        }
        return {};
    };
}

/// Keeps the bytes in a shared buffer, so that the reader can be copied.
FileReader bytes_reader(std::vector<u8> bytes) {
    auto data = std::make_shared<const std::vector<u8>>(std::move(bytes));
    return [data](u64 offset, std::span<u8> out) -> Result<void> {
        if (offset > data->size() || out.size() > data->size() - offset) {
            return Error{ErrorCode::invalid_argument, "The read is past the end of the bytes."};
        }
        std::memcpy(out.data(), data->data() + offset, out.size());
        return {};
    };
}

/// Adds the root folder as node 0.
IsoBuilder::IsoBuilder() {
    Node root;
    root.folder = true;
    nodes_.push_back(std::move(root));
}

/// Makes the ISO name from the characters of the name, and cuts the base and the extension to the lengths of the
/// level. A file always has a dot.
std::string IsoBuilder::iso_name(std::string_view name, bool folder, s32 level) {
    const usize dot = folder ? std::string_view::npos : name.rfind('.');
    std::string base = to_iso_chars(dot == std::string_view::npos ? name : name.substr(0, dot), false);
    std::string ext = dot == std::string_view::npos ? std::string() : to_iso_chars(name.substr(dot + 1), false);
    if (base.empty()) {
        base = "_";
    }
    if (folder) {
        base.resize(std::min<usize>(base.size(), level == 1 ? 8 : 31));
        return base;
    }
    if (level == 1) {
        base.resize(std::min<usize>(base.size(), 8));
        ext.resize(std::min<usize>(ext.size(), 3));
    } else {
        // Name, dot and extension have at most 30 characters, and the extension keeps at least 3 of them.
        ext.resize(std::min<usize>(ext.size(), 26));
        base.resize(std::min<usize>(base.size(), 29 - ext.size()));
    }
    return base + "." + ext;
}

/// Splits the path, and adds the folders that are not there.
Result<std::pair<usize, std::string>> IsoBuilder::parent_of(std::string_view path, const DateTime& modified) {
    std::vector<std::string_view> parts;
    usize start = 0;
    while (start <= path.size()) {
        const usize slash = path.find('/', start);
        const std::string_view part =
            path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (!part.empty()) {
            if (part == "." || part == "..") {
                return Error{ErrorCode::invalid_argument, "The path has \".\" or \"..\"."};
            }
            parts.push_back(part);
        }
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    if (parts.empty()) {
        return Error{ErrorCode::invalid_argument, "The path has no name."};
    }
    usize at = 0;
    for (usize i = 0; i + 1 < parts.size(); ++i) {
        const auto& kids = nodes_[at].children;
        const auto it = std::find_if(kids.begin(), kids.end(), [&](usize k) { return nodes_[k].name == parts[i]; });
        if (it == kids.end()) {
            Node folder;
            folder.name = std::string(parts[i]);
            folder.folder = true;
            folder.modified = modified;
            folder.parent = at;
            nodes_.push_back(std::move(folder));
            nodes_[at].children.push_back(nodes_.size() - 1);
            at = nodes_.size() - 1;
        } else if (!nodes_[*it].folder) {
            return Error{ErrorCode::invalid_argument, std::string(parts[i]) + " is a file, not a folder."};
        } else {
            at = *it;
        }
    }
    return std::make_pair(at, std::string(parts.back()));
}

/// Adds the folder, or changes the date and the flag of a folder that is there.
Result<void> IsoBuilder::add_folder(std::string_view path, const DateTime& modified, bool hidden) {
    auto parent = parent_of(path, modified);
    if (!parent.ok()) {
        return parent.error();
    }
    const auto& [at, name] = parent.value();
    for (const usize k : nodes_[at].children) {
        if (nodes_[k].name == name) {
            if (!nodes_[k].folder) {
                return Error{ErrorCode::conflict, name + " is a file already."};
            }
            nodes_[k].modified = modified;
            nodes_[k].hidden = hidden;
            return {};
        }
    }
    Node folder;
    folder.name = name;
    folder.folder = true;
    folder.hidden = hidden;
    folder.modified = modified;
    folder.parent = at;
    nodes_.push_back(std::move(folder));
    nodes_[at].children.push_back(nodes_.size() - 1);
    return {};
}

/// Finds the folder, checks that the name is new, then puts the node into the folder.
Result<void> IsoBuilder::add_node(std::string_view path, Node file) {
    auto parent = parent_of(path, file.modified);
    if (!parent.ok()) {
        return parent.error();
    }
    const auto& [at, name] = parent.value();
    for (const usize k : nodes_[at].children) {
        if (nodes_[k].name == name) {
            return Error{ErrorCode::conflict, "The volume has " + std::string(path) + " already."};
        }
    }
    file.name = name;
    file.parent = at;
    nodes_.push_back(std::move(file));
    nodes_[at].children.push_back(nodes_.size() - 1);
    return {};
}

/// Adds the file. A second file with the same path is a conflict.
Result<void> IsoBuilder::add_file(std::string_view path, u64 size, const DateTime& modified, FileReader read,
                                  bool hidden) {
    if (!read) {
        return Error{ErrorCode::invalid_argument, "The file has no reader."};
    }
    Node file;
    file.hidden = hidden;
    file.modified = modified;
    file.size = size;
    file.read = std::move(read);
    return add_node(path, std::move(file));
}

/// Drops empty extents, checks that the others give the size, then adds the file with its extents and no reader.
Result<void> IsoBuilder::add_existing_file(std::string_view path, u64 size, const DateTime& modified,
                                           std::vector<Extent> extents, bool hidden) {
    // An empty file has an extent of length 0 in its record: it points to no data.
    std::erase_if(extents, [](const Extent& e) { return e.length == 0; });
    u64 sum = 0;
    for (const Extent& e : extents) {
        if (e.length > 0xFFFFFFFFULL) {
            return Error{ErrorCode::invalid_argument, "An extent of " + std::string(path) + " has a bad length."};
        }
        sum += e.length;
    }
    if (sum != size || (size != 0 && extents.empty())) {
        return Error{ErrorCode::invalid_argument, "The extents of " + std::string(path) + " do not give its size."};
    }
    Node file;
    file.hidden = hidden;
    file.modified = modified;
    file.size = size;
    file.existing = std::move(extents);
    return add_node(path, std::move(file));
}

/// Keeps the place as the one extent of the file.
Result<void> IsoBuilder::add_placed_file(std::string_view path, const DateTime& modified, const IsoPlacedFile& placed) {
    if (placed.size == 0 || placed.size > 0xFFFFFFFFULL || placed.block > 0xFFFFFFFFULL) {
        return Error{ErrorCode::invalid_argument, "The place of " + std::string(path) + " is not correct."};
    }
    Node file;
    file.modified = modified;
    file.size = placed.size;
    file.existing.push_back({placed.block, placed.size});
    file.placed = true;
    file.form2 = placed.form2;
    file.xa_file = placed.xa_file;
    return add_node(path, std::move(file));
}

/// Checks the block size of the sink, then places and writes the volume.
Result<IsoBuildResult> IsoBuilder::build(BlockSink& sink, const IsoBuildOptions& options) {
    if (sink.block_size() != kBlock) {
        return Error{ErrorCode::invalid_argument, "ISO 9660 needs a sink with 2048-byte blocks."};
    }
    return run(&sink, options);
}

/// Places the volume without a sink.
Result<IsoBuildResult> IsoBuilder::plan(const IsoBuildOptions& options) {
    return run(nullptr, options);
}

/// Gives the names, sorts the folders, places the descriptors, the path tables, the folders and the file data, and
/// then writes them in block order when there is a sink.
Result<IsoBuildResult> IsoBuilder::run(BlockSink* sink, const IsoBuildOptions& options) {
    if (options.level < 1 || options.level > 3) {
        return Error{ErrorCode::invalid_argument, "The ISO 9660 level must be 1, 2 or 3."};
    }
    if (options.max_extent_bytes == 0 || options.max_extent_bytes % kBlock != 0 ||
        options.max_extent_bytes > 0xFFFFF800ULL) {
        return Error{ErrorCode::invalid_argument, "The largest extent must be a multiple of 2048 up to 0xFFFFF800."};
    }
    const bool udf = options.udf != UdfRevision::none;
    const bool iso = options.iso9660;
    const bool joliet = iso && options.joliet;
    if (!iso && !udf) {
        return Error{ErrorCode::invalid_argument, "Choose ISO 9660, UDF or both."};
    }
    if (udf && options.udf != UdfRevision::r1_02 && options.udf != UdfRevision::r1_50 &&
        options.udf != UdfRevision::r2_00 && options.udf != UdfRevision::r2_01 && options.udf != UdfRevision::r2_50 &&
        options.udf != UdfRevision::r2_60) {
        return Error{ErrorCode::unsupported, "The builder writes UDF 1.02, 1.50, 2.00, 2.01, 2.50 and 2.60."};
    }
    if (udf && options.xa) {
        return Error{ErrorCode::unsupported, "A CD-ROM XA volume cannot have UDF."};
    }
    const bool boot = !options.boot.empty();
    if (boot && !iso) {
        return Error{ErrorCode::invalid_argument, "A bootable disc needs ISO 9660."};
    }
    if (auto ok = el_torito::check_entries(options.boot); !ok.ok()) {
        return ok.error();
    }
    const auto find_platform = [&](BootPlatform platform) {
        return std::find_if(options.boot.begin(), options.boot.end(),
                            [&](const BootEntry& e) { return e.platform == platform; });
    };
    const auto efi_entry = find_platform(BootPlatform::efi);
    const auto bios_entry = find_platform(BootPlatform::x86);
    if (options.hybrid) {
        if (efi_entry == options.boot.end() && options.hybrid_code.empty()) {
            return Error{ErrorCode::invalid_argument, "A hybrid image needs a UEFI boot entry or BIOS boot code."};
        }
        if (!options.hybrid_code.empty() && bios_entry == options.boot.end()) {
            return Error{ErrorCode::invalid_argument, "The hybrid BIOS boot code needs a BIOS boot entry."};
        }
        if (options.session_start != 0) {
            return Error{ErrorCode::invalid_argument, "A hybrid image must start at block 0."};
        }
    }
    for (const Node& n : nodes_) {
        if (n.existing.empty()) {
            continue;
        }
        if (udf) {
            return Error{ErrorCode::unsupported, "A volume with files of an earlier session cannot have UDF."};
        }
        for (const Extent& e : n.existing) {
            if (!n.placed && e.block + (e.length + kBlock - 1) / kBlock > options.session_start) {
                return Error{ErrorCode::invalid_argument,
                             "The file " + n.name + " of an earlier session is not before the session start."};
            }
        }
    }
    IsoBuildResult result;
    for (usize i = 1; i < nodes_.size(); ++i) {
        const Node& n = nodes_[i];
        if (n.folder) {
            ++result.folders;
            continue;
        }
        ++result.files;
        if (iso && n.size > options.max_extent_bytes && options.level < 3) {
            return Error{ErrorCode::unsupported,
                         n.name + " is too large for one extent. Use ISO 9660 level 3 for files of 4 GiB and more."};
        }
    }

    // The names of each tree, and the order of the records: ISO 9660 and Joliet sort the names by their bytes.
    std::vector<std::vector<u8>> iso_ids(nodes_.size());
    std::vector<std::vector<u8>> joliet_ids(nodes_.size());
    for (const Node& folder : nodes_) {
        if (!folder.folder) {
            continue;
        }
        std::set<std::string> iso_used;
        std::set<std::u16string> joliet_used;
        for (const usize k : folder.children) {
            const Node& n = nodes_[k];
            const usize max_len = n.folder ? (options.level == 1 ? 8 : 31) : (options.level == 1 ? 12 : 30);
            std::string short_id = unique_name(iso_name(n.name, n.folder, options.level), iso_used, max_len, n.folder);
            if (!n.folder) {
                short_id += ";1";
            }
            iso_ids[k].assign(short_id.begin(), short_id.end());
            const std::u16string jn = unique_name(joliet_name(n.name), joliet_used, kJolietMax, n.folder);
            auto& id = joliet_ids[k];
            id.resize(jn.size() * 2);
            for (usize i = 0; i < jn.size(); ++i) {
                put_be16(&id[2 * i], jn[i]);
            }
        }
    }

    // The UDF names: OSTA compressed Unicode of at most 255 bytes.
    std::vector<std::vector<u8>> udf_ids(nodes_.size());
    if (udf) {
        for (usize i = 1; i < nodes_.size(); ++i) {
            udf_ids[i] = udf::name_bytes(nodes_[i].name);
            if (udf_ids[i].empty()) {
                return Error{ErrorCode::invalid_argument, nodes_[i].name + " is too long for a UDF name."};
            }
        }
    }

    // The folders of one tree in path table order: by level, then by parent, then by name.
    const auto plan_tree = [&](const std::vector<std::vector<u8>>& ids) {
        std::vector<DirLayout> dirs;
        dirs.push_back({0, 0, {}, {}, 0, 0});
        for (usize d = 0; d < dirs.size(); ++d) {
            std::vector<usize> order = nodes_[dirs[d].node].children;
            std::sort(order.begin(), order.end(), [&](usize a, usize b) { return id_less(ids[a], ids[b]); });
            dirs[d].order = order;
            for (const usize k : order) {
                dirs[d].ids.push_back(ids[k]);
                if (nodes_[k].folder) {
                    dirs.push_back({k, d, {}, {}, 0, 0});
                }
            }
        }
        // The size of each folder: "." and "..", then a record for each extent of each entry. A record does not
        // cross a block edge.
        for (auto& dir : dirs) {
            u64 used = 2 * record_length(1, options.xa);
            u64 blocks = 1;
            for (usize i = 0; i < dir.order.size(); ++i) {
                const Node& n = nodes_[dir.order[i]];
                const u64 extents = !n.existing.empty() ? n.existing.size()
                                    : n.folder || n.size == 0
                                        ? 1
                                        : (n.size + options.max_extent_bytes - 1) / options.max_extent_bytes;
                const usize len = record_length(dir.ids[i].size(), options.xa);
                for (u64 e = 0; e < extents; ++e) {
                    if (used + len > kBlock) {
                        ++blocks;
                        used = 0;
                    }
                    used += len;
                }
            }
            dir.bytes = blocks * kBlock;
        }
        return dirs;
    };
    std::vector<DirLayout> iso_dirs = iso ? plan_tree(iso_ids) : std::vector<DirLayout>{};
    std::vector<DirLayout> joliet_dirs = joliet ? plan_tree(joliet_ids) : std::vector<DirLayout>{};

    // The size of a path table: 8 bytes, the name and a pad byte for an odd name, for each folder.
    const auto path_table_bytes = [](const std::vector<DirLayout>& dirs) {
        u64 bytes = 0;
        for (usize d = 0; d < dirs.size(); ++d) {
            u64 len = 1;
            if (d != 0) {
                const DirLayout& parent = dirs[dirs[d].parent_dir];
                const auto it = std::find(parent.order.begin(), parent.order.end(), dirs[d].node);
                len = parent.ids[static_cast<usize>(it - parent.order.begin())].size();
            }
            bytes += 8 + len + (len % 2);
        }
        return bytes;
    };
    const u64 iso_pt_bytes = path_table_bytes(iso_dirs);
    const u64 joliet_pt_bytes = joliet ? path_table_bytes(joliet_dirs) : 0;

    // The places of all parts, from the session start: the volume descriptors, the UDF recognition sequence, and
    // with UDF the partition from block 257 with the file set, the UDF entries and folders. From UDF 2.50, the
    // partition starts with the entries of the metadata file and its mirror. The file set, the entries and the
    // folders are then in the metadata file, which starts on a block of 32, and the mirror is a copy of it.
    constexpr u64 kPart = udf::kPartitionStart;
    const bool metadata = static_cast<u16>(options.udf) >= 0x0250;
    u64 next = kFirstDescriptor + (iso ? 2U + (boot ? 1U : 0U) + (joliet ? 1U : 0U) : 0U);
    const u64 recognition = next;
    std::vector<u64> entry_block(nodes_.size(), 0);
    std::vector<u64> fid_block(nodes_.size(), 0);
    std::vector<u64> fid_bytes(nodes_.size(), 0);
    u64 meta_base = kPart;
    u64 meta_blocks = 0;
    if (udf) {
        meta_base = metadata ? kPart + udf::kMetadataUnit : kPart;
        next = meta_base + 2;
        for (usize i = 0; i < nodes_.size(); ++i) {
            entry_block[i] = next++;
        }
        for (usize i = 0; i < nodes_.size(); ++i) {
            if (!nodes_[i].folder) {
                continue;
            }
            u64 bytes = udf::file_id_length(0);
            for (const usize k : nodes_[i].children) {
                bytes += udf::file_id_length(udf_ids[k].size());
            }
            fid_block[i] = next;
            fid_bytes[i] = bytes;
            next += blocks_for(bytes);
        }
        if (metadata) {
            meta_blocks = (next - meta_base + udf::kMetadataUnit - 1) / udf::kMetadataUnit * udf::kMetadataUnit;
            next = meta_base + 2 * meta_blocks;
        }
    }
    const u64 iso_pt_blocks = iso ? std::max(blocks_for(iso_pt_bytes), options.path_table_blocks) : 0;
    const u64 joliet_pt_blocks = joliet ? std::max(blocks_for(joliet_pt_bytes), options.path_table_blocks) : 0;
    const u64 iso_pt_l = next;
    next += iso_pt_blocks;
    const u64 iso_pt_m = next;
    next += iso_pt_blocks;
    const u64 joliet_pt_l = next;
    next += joliet_pt_blocks;
    const u64 joliet_pt_m = next;
    next += joliet_pt_blocks;
    for (auto* dirs : {&iso_dirs, &joliet_dirs}) {
        for (auto& dir : *dirs) {
            dir.block = next;
            next += dir.bytes / kBlock;
        }
    }
    // The boot catalog and the boot images, before the file data.
    const u64 catalog_block = next;
    std::vector<u64> boot_block(options.boot.size(), 0);
    if (boot) {
        ++next;
        for (usize j = 0; j < options.boot.size(); ++j) {
            boot_block[j] = next;
            next += blocks_for(options.boot[j].size);
        }
    }
    if (options.data_align == 0) {
        return Error{ErrorCode::invalid_argument, "The data alignment must be 1 or more blocks."};
    }
    // The file data starts on a multiple of data_align (from the disc start), then data_padding empty blocks.
    const u64 disc_next = options.session_start + next;
    next += (options.data_align - disc_next % options.data_align) % options.data_align + options.data_padding;
    std::vector<u64> data_block(nodes_.size(), 0);
    for (usize i = 1; i < nodes_.size(); ++i) {
        if (!nodes_[i].folder && nodes_[i].existing.empty()) {
            data_block[i] = next;
            next += blocks_for(nodes_[i].size);
        }
    }
    for (const Node& n : nodes_) {
        if (n.placed && n.existing.front().block < options.session_start + next) {
            return Error{ErrorCode::invalid_argument, "The place of " + n.name + " is in the folders or in a file."};
        }
    }
    if (!udf) {
        next = std::max(next, options.volume_blocks);
    }
    // UDF ends with a second anchor in the last block.
    const u64 last_anchor = next;
    const u64 total = next + (udf ? 1 : 0);
    if (options.session_start + total > 0xFFFFFFFFULL) {
        return Error{ErrorCode::unsupported, "The volume is too large for ISO 9660 and UDF."};
    }

    // The UDF entries of the files: allocation descriptors of up to 1 GiB, in one block. Next to a metadata
    // partition, the data of a file is in partition 0, so the entry uses long allocation descriptors.
    std::vector<udf::FileEntryInfo> entries;
    udf::Volume volume;
    if (udf) {
        entries.resize(nodes_.size());
        for (usize i = 0; i < nodes_.size(); ++i) {
            const Node& n = nodes_[i];
            udf::FileEntryInfo& e = entries[i];
            e.location = static_cast<u32>(entry_block[i] - meta_base);
            e.folder = n.folder;
            e.unique_id = i == 0 ? 0 : udf::kFirstUniqueId + i - 1;
            if (n.folder) {
                e.size = fid_bytes[i];
                e.extents.push_back({static_cast<u32>(fid_bytes[i]), static_cast<u32>(fid_block[i] - meta_base)});
                e.links = 1;
                for (const usize k : n.children) {
                    e.links = static_cast<u16>(e.links + (nodes_[k].folder ? 1 : 0));
                }
                continue;
            }
            e.size = n.size;
            e.descriptors = metadata ? udf::Descriptors::long_ad : udf::Descriptors::short_ad;
            for (u64 done = 0; done < n.size;) {
                const u64 part = std::min(n.size - done, udf::kMaxExtent);
                e.extents.push_back({static_cast<u32>(part), static_cast<u32>(data_block[i] + done / kBlock - kPart)});
                done += part;
            }
            if (e.extents.size() > (metadata ? udf::kMaxLongExtentsPerEntry : udf::kMaxExtentsPerEntry)) {
                return Error{ErrorCode::unsupported, n.name + " is too large for one UDF file entry."};
            }
        }
        volume.revision = static_cast<u16>(options.udf);
        volume.header = options.header;
        volume.recorded = options.header.modified.valid() ? options.header.modified : options.header.created;
        volume.session_start = options.session_start;
        volume.partition_length = static_cast<u32>(last_anchor - kPart);
        volume.root_entry = static_cast<u32>(entry_block[0] - meta_base);
        volume.metadata_file = 0;
        volume.metadata_mirror = 1;
        volume.next_unique_id = udf::kFirstUniqueId + nodes_.size() - 1;
        volume.files = static_cast<u32>(result.files);
        volume.folders = static_cast<u32>(result.folders + 1);
    }
    const auto abs = [&](u64 block) { return static_cast<u32>(options.session_start + block); };

    // The blocks that end a record, and the first block of each file.
    result.blocks = total;
    if (iso) {
        result.record_ends.push_back(kFirstDescriptor + 1U + (boot ? 1U : 0U) + (joliet ? 1U : 0U));
    }
    for (const auto* dirs : {&iso_dirs, &joliet_dirs}) {
        for (const auto& dir : *dirs) {
            result.record_ends.push_back(dir.block + dir.bytes / kBlock - 1);
        }
    }
    for (usize i = 1; i < nodes_.size(); ++i) {
        if (nodes_[i].folder) {
            continue;
        }
        std::string path;
        for (usize k = i; k != 0; k = nodes_[k].parent) {
            path.insert(0, "/" + nodes_[k].name);
        }
        if (!nodes_[i].existing.empty()) {
            result.file_blocks.push_back({path, nodes_[i].existing.front().block});
            continue;
        }
        result.file_blocks.push_back({path, nodes_[i].size == 0 ? 0 : options.session_start + data_block[i]});
        if (nodes_[i].size != 0) {
            result.record_ends.push_back(data_block[i] + blocks_for(nodes_[i].size) - 1);
        }
    }
    std::sort(result.record_ends.begin(), result.record_ends.end());
    if (sink == nullptr) {
        return result;
    }

    // The directory of each folder node in a tree.
    const auto dir_index_of = [&](const std::vector<DirLayout>& dirs) {
        std::vector<usize> index(nodes_.size(), 0);
        for (usize d = 0; d < dirs.size(); ++d) {
            index[dirs[d].node] = d;
        }
        return index;
    };

    // Writes a directory record and gives its length.
    // The record in the volume descriptor never has the XA field.
    const auto put_record = [&](u8* p, u32 block, u32 length, const DateTime& date, u8 flags, std::span<const u8> id,
                                bool xa) {
        const usize len = record_length(id.size(), xa);
        std::memset(p, 0, len);
        p[0] = static_cast<u8>(len);
        put_both32(p + 2, block);
        put_both32(p + 10, length);
        put_record_date(p + 18, date);
        p[25] = flags;
        put_both16(p + 28, 1);
        p[32] = static_cast<u8>(id.size());
        std::memcpy(p + 33, id.data(), id.size());
        if (xa) {
            u8* x = p + len - kXaBytes;
            put_be16(x + 4, (flags & kDirectory) != 0 ? kXaFolder : kXaFile);
            x[6] = 'X';
            x[7] = 'A';
        }
        return len;
    };

    // The volume descriptors.
    const VolumeHeader& h = options.header;
    const DateTime& root_date = h.modified.valid() ? h.modified : h.created;
    const auto put_descriptor = [&](u8* d, bool is_joliet, const std::vector<DirLayout>& dirs, u64 pt_bytes, u64 pt_l,
                                    u64 pt_m) {
        d[0] = is_joliet ? 2 : 1;
        std::memcpy(d + 1, "CD001", 5);
        d[6] = 1;
        const auto text = [&](usize at, usize n, std::string_view value, bool a_chars) {
            if (is_joliet) {
                put_joliet_text(d + at, n, value);
            } else {
                put_text(d + at, n, value, a_chars);
            }
        };
        text(8, 32, h.system, true);
        text(40, 32, h.label, false);
        put_both32(d + 80, abs(total));
        if (is_joliet) {
            d[88] = '%';
            d[89] = '/';
            d[90] = 'E';
        }
        put_both16(d + 120, 1);
        put_both16(d + 124, 1);
        put_both16(d + 128, kBlock);
        put_both32(d + 132, static_cast<u32>(pt_bytes));
        put_le32(d + 140, abs(pt_l));
        put_be32(d + 148, abs(pt_m));
        const std::array<u8, 1> self{0};
        put_record(d + 156, abs(dirs[0].block), static_cast<u32>(dirs[0].bytes), root_date, kDirectory, self, false);
        text(190, 128, h.volume_set, false);
        text(318, 128, h.publisher, true);
        text(446, 128, h.preparer, true);
        text(574, 128, h.application, true);
        text(702, 37, h.copyright_file, false);
        text(739, 37, h.abstract_file, false);
        text(776, 37, h.bibliographic_file, false);
        put_volume_date(d + 813, h.created);
        put_volume_date(d + 830, h.modified);
        put_volume_date(d + 847, h.expires);
        put_volume_date(d + 864, h.effective);
        d[881] = 1;
        if (options.xa && !is_joliet) {
            std::memcpy(d + 1024, "CD-XA001", 8);
        }
    };

    // The blocks before the partition: the volume descriptors, and with UDF the recognition sequence, both
    // volume descriptor sequences, the integrity sequence and the first anchor.
    std::vector<u8> head(static_cast<usize>(udf ? kPart : recognition) * kBlock, 0);
    const auto block_span = [&](std::vector<u8>& bytes, u64 first, u64 count) {
        return std::span<u8>(bytes.data() + first * kBlock, static_cast<usize>(count * kBlock));
    };
    if (iso) {
        u8* desc = head.data() + kFirstDescriptor * kBlock;
        put_descriptor(desc, false, iso_dirs, iso_pt_bytes, iso_pt_l, iso_pt_m);
        if (boot) {
            desc += kBlock;
            el_torito::write_boot_record(std::span<u8>(desc, kBlock), abs(catalog_block));
        }
        if (options.hybrid) {
            el_torito::Hybrid mbr;
            mbr.code = options.hybrid_code;
            if (bios_entry != options.boot.end()) {
                mbr.bios_block = abs(boot_block[static_cast<usize>(bios_entry - options.boot.begin())]);
            }
            if (efi_entry != options.boot.end()) {
                mbr.efi_block = abs(boot_block[static_cast<usize>(efi_entry - options.boot.begin())]);
                mbr.efi_bytes = efi_entry->size;
            }
            mbr.total_blocks = total;
            const std::string& label = options.header.label;
            const u32 label_crc =
                crc16_ccitt(std::span<const u8>(reinterpret_cast<const u8*>(label.data()), label.size()));
            mbr.signature = (label_crc << 16U) | static_cast<u32>(total & 0xFFFFU);
            el_torito::write_hybrid_mbr(std::span<u8>(head.data(), 512), mbr);
        }
        if (joliet) {
            desc += kBlock;
            put_descriptor(desc, true, joliet_dirs, joliet_pt_bytes, joliet_pt_l, joliet_pt_m);
        }
        desc += kBlock;
        desc[0] = 255;
        std::memcpy(desc + 1, "CD001", 5);
        desc[6] = 1;
    }
    if (udf) {
        udf::write_recognition(block_span(head, recognition, 3), volume);
        udf::write_sequence(block_span(head, udf::kMainVds, udf::kVdsBlocks), udf::kMainVds, volume);
        udf::write_sequence(block_span(head, udf::kReserveVds, udf::kVdsBlocks), udf::kReserveVds, volume);
        udf::write_integrity(block_span(head, udf::kIntegrity, udf::kIntegrityBlocks), volume);
        udf::write_anchor(block_span(head, udf::kAnchor, 1), udf::kAnchor, volume);
    }
    if (auto ok = sink->write(0, head); !ok.ok()) {
        return ok.error();
    }

    // The UDF file set, the file entries and the folders, in the order of their blocks.
    if (udf) {
        std::vector<u8> meta(static_cast<usize>((iso_pt_l - kPart) * kBlock), 0);
        udf::write_file_set(block_span(meta, meta_base - kPart, 2), volume);
        for (usize i = 0; i < nodes_.size(); ++i) {
            udf::write_file_entry(block_span(meta, entry_block[i] - kPart, 1), entries[i], volume);
        }
        for (usize i = 0; i < nodes_.size(); ++i) {
            const Node& n = nodes_[i];
            if (!n.folder) {
                continue;
            }
            const u64 first = fid_block[i] - kPart;
            const u64 location = fid_block[i] - meta_base;
            usize pos = 0;
            const auto put_fid = [&](u8 characteristics, std::span<const u8> name, usize entry) {
                const udf::FileIdInfo f{static_cast<u32>(location + pos / kBlock), characteristics, name,
                                        entries[entry].location, entries[entry].unique_id};
                pos += udf::write_file_id(meta.data() + first * kBlock + pos, f, volume);
            };
            put_fid(udf::kFolderFid | udf::kParentFid, {}, n.parent);
            for (const usize k : n.children) {
                const Node& c = nodes_[k];
                const u8 bits = static_cast<u8>((c.folder ? udf::kFolderFid : 0) | (c.hidden ? udf::kHiddenFid : 0));
                put_fid(bits, udf_ids[k], k);
            }
        }
        if (metadata) {
            // The entries of the metadata file and its mirror in blocks 0 and 1 of partition 0, and the copy.
            const u64 base = meta_base - kPart;
            const auto bytes = static_cast<std::ptrdiff_t>(meta_blocks * kBlock);
            std::copy(meta.begin() + static_cast<std::ptrdiff_t>(base * kBlock),
                      meta.begin() + static_cast<std::ptrdiff_t>(base * kBlock) + bytes,
                      meta.begin() + static_cast<std::ptrdiff_t>(base * kBlock) + bytes);
            for (const u32 mirror : {0U, 1U}) {
                udf::FileEntryInfo e;
                e.location = mirror;
                e.type = mirror == 0 ? udf::kTypeMetadata : udf::kTypeMetadataMirror;
                e.size = meta_blocks * kBlock;
                e.modified = volume.recorded;
                e.extents.push_back(
                    {static_cast<u32>(meta_blocks * kBlock), static_cast<u32>(base + mirror * meta_blocks)});
                udf::write_file_entry(block_span(meta, mirror, 1), e, volume);
            }
        }
        if (auto ok = sink->write(kPart, meta); !ok.ok()) {
            return ok.error();
        }
    }

    // The path tables: little-endian and big-endian.
    const auto write_path_tables = [&](const std::vector<DirLayout>& dirs, u64 bytes, u64 at_l,
                                       u64 at_m) -> Result<void> {
        for (const bool big : {false, true}) {
            std::vector<u8> table(static_cast<usize>(std::max(blocks_for(bytes), options.path_table_blocks) * kBlock),
                                  0);
            usize pos = 0;
            for (usize d = 0; d < dirs.size(); ++d) {
                std::span<const u8> id;
                const std::array<u8, 1> root{0};
                if (d == 0) {
                    id = root;
                } else {
                    const DirLayout& parent = dirs[dirs[d].parent_dir];
                    const auto it = std::find(parent.order.begin(), parent.order.end(), dirs[d].node);
                    id = parent.ids[static_cast<usize>(it - parent.order.begin())];
                }
                u8* p = table.data() + pos;
                p[0] = static_cast<u8>(id.size());
                if (big) {
                    put_be32(p + 2, abs(dirs[d].block));
                    put_be16(p + 6, static_cast<u32>(dirs[d].parent_dir + 1));
                } else {
                    put_le32(p + 2, abs(dirs[d].block));
                    put_le16(p + 6, static_cast<u32>(dirs[d].parent_dir + 1));
                }
                std::memcpy(p + 8, id.data(), id.size());
                pos += 8 + id.size() + (id.size() % 2);
            }
            if (auto ok = sink->write(big ? at_m : at_l, table); !ok.ok()) {
                return ok;
            }
        }
        return {};
    };
    if (iso) {
        if (auto ok = write_path_tables(iso_dirs, iso_pt_bytes, iso_pt_l, iso_pt_m); !ok.ok()) {
            return ok.error();
        }
    }
    if (joliet) {
        if (auto ok = write_path_tables(joliet_dirs, joliet_pt_bytes, joliet_pt_l, joliet_pt_m); !ok.ok()) {
            return ok.error();
        }
    }

    // The folders of both trees.
    for (const auto* dirs : {&iso_dirs, &joliet_dirs}) {
        const std::vector<usize> dir_index = dir_index_of(*dirs);
        for (const auto& dir : *dirs) {
            std::vector<u8> data(static_cast<usize>(dir.bytes), 0);
            usize pos = 0;
            const Node& self = nodes_[dir.node];
            const DirLayout& parent = (*dirs)[dir.parent_dir];
            const std::array<u8, 1> dot{0};
            const std::array<u8, 1> dotdot{1};
            const DateTime& self_date = dir.node == 0 ? root_date : self.modified;
            pos += put_record(data.data() + pos, abs(dir.block), static_cast<u32>(dir.bytes), self_date, kDirectory,
                              dot, options.xa);
            pos +=
                put_record(data.data() + pos, abs(parent.block), static_cast<u32>(parent.bytes),
                           parent.node == 0 ? root_date : nodes_[parent.node].modified, kDirectory, dotdot, options.xa);
            for (usize i = 0; i < dir.order.size(); ++i) {
                const usize k = dir.order[i];
                const Node& n = nodes_[k];
                const usize len = record_length(dir.ids[i].size(), options.xa);
                const u8 hidden = n.hidden ? kHidden : 0;
                if (n.folder) {
                    const DirLayout& sub = (*dirs)[dir_index[k]];
                    if (pos % kBlock + len > kBlock) {
                        pos += kBlock - pos % kBlock;
                    }
                    pos += put_record(data.data() + pos, abs(sub.block), static_cast<u32>(sub.bytes), n.modified,
                                      static_cast<u8>(kDirectory | hidden), dir.ids[i], options.xa);
                    continue;
                }
                if (!n.existing.empty()) {
                    for (usize j = 0; j < n.existing.size(); ++j) {
                        if (pos % kBlock + len > kBlock) {
                            pos += kBlock - pos % kBlock;
                        }
                        const u8 more = j + 1 < n.existing.size() ? kMultiExtent : 0;
                        u8* record = data.data() + pos;
                        pos += put_record(record, static_cast<u32>(n.existing[j].block),
                                          static_cast<u32>(n.existing[j].length), n.modified,
                                          static_cast<u8>(hidden | more), dir.ids[i], options.xa);
                        if (n.placed && options.xa) {
                            u8* x = record + len - kXaBytes;
                            put_be16(x + 4, n.form2 ? kXaForm2File : kXaFile);
                            x[8] = n.xa_file;
                        }
                    }
                    continue;
                }
                u64 left = n.size;
                u64 block = data_block[k];
                do {
                    const u64 part = std::min(left, options.max_extent_bytes);
                    left -= part;
                    if (pos % kBlock + len > kBlock) {
                        pos += kBlock - pos % kBlock;
                    }
                    const u8 more = left > 0 ? kMultiExtent : 0;
                    pos += put_record(data.data() + pos, abs(block), static_cast<u32>(part), n.modified,
                                      static_cast<u8>(hidden | more), dir.ids[i], options.xa);
                    block += blocks_for(part);
                } while (left > 0);
            }
            if (auto ok = sink->write(dir.block, data); !ok.ok()) {
                return ok.error();
            }
        }
    }

    // The boot images, with the boot information table where asked, then the catalog with the partition type of each
    // hard disk image.
    if (boot) {
        std::vector<u32> images;
        std::vector<u8> system_types;
        std::vector<u8> catalog(kBlock, 0);
        std::vector<std::vector<u8>> data(options.boot.size());
        for (usize j = 0; j < options.boot.size(); ++j) {
            const BootEntry& e = options.boot[j];
            data[j].assign(static_cast<usize>(blocks_for(e.size) * kBlock), 0);
            if (auto ok = e.read(0, std::span<u8>(data[j].data(), static_cast<usize>(e.size))); !ok.ok()) {
                return ok.error();
            }
            if (e.info_table) {
                el_torito::write_info_table(std::span<u8>(data[j].data(), static_cast<usize>(e.size)),
                                            abs(kFirstDescriptor), abs(boot_block[j]));
            }
            images.push_back(abs(boot_block[j]));
            system_types.push_back(e.emulation == BootEmulation::hard_disk ? data[j][0x1BE + 4] : u8{0});
        }
        el_torito::write_catalog(catalog, options.boot, images, system_types);
        if (auto ok = sink->write(catalog_block, catalog); !ok.ok()) {
            return ok.error();
        }
        for (usize j = 0; j < options.boot.size(); ++j) {
            if (auto ok = sink->write(boot_block[j], data[j]); !ok.ok()) {
                return ok.error();
            }
        }
    }

    // The file data, in parts of kChunkBlocks blocks. The last block of each file is padded with zeros.
    std::vector<u8> chunk(static_cast<usize>(kChunkBlocks) * kBlock);
    for (usize k = 1; k < nodes_.size(); ++k) {
        const Node& n = nodes_[k];
        if (n.folder || n.size == 0 || !n.existing.empty()) {
            continue;
        }
        u64 done = 0;
        while (done < n.size) {
            const auto part = static_cast<usize>(std::min<u64>(n.size - done, chunk.size()));
            if (auto ok = n.read(done, std::span<u8>(chunk.data(), part)); !ok.ok()) {
                return ok.error();
            }
            const auto padded = static_cast<usize>(blocks_for(part) * kBlock);
            std::fill(chunk.begin() + static_cast<std::ptrdiff_t>(part),
                      chunk.begin() + static_cast<std::ptrdiff_t>(padded), u8{0});
            if (auto ok = sink->write(data_block[k] + done / kBlock, std::span<const u8>(chunk.data(), padded));
                !ok.ok()) {
                return ok.error();
            }
            done += part;
        }
    }

    // The second UDF anchor in the last block.
    if (udf) {
        std::vector<u8> anchor(kBlock, 0);
        udf::write_anchor(anchor, last_anchor, volume);
        if (auto ok = sink->write(last_anchor, anchor); !ok.ok()) {
            return ok.error();
        }
    }
    return result;
}

}  // namespace dc::fs

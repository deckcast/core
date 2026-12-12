// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cdi.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <set>

namespace dc::fs {

namespace {

/// The sync pattern at the start of each raw sector.
constexpr std::array<u8, 12> kSync{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
/// The sectors before block 0 (00:02:00).
constexpr u32 kLeadFrames = 150;

/// Builds the EDC table: the CRC polynomial 0x8001801B, processed least significant bit first.
constexpr std::array<u32, 256> make_edc_table() noexcept {
    std::array<u32, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 v = i;
        for (int k = 0; k < 8; ++k) {
            v = (v >> 1) ^ ((v & 1U) != 0 ? 0xD8018001U : 0U);
        }
        t[i] = v;
    }
    return t;
}

constexpr std::array<u32, 256> kEdc = make_edc_table();

/// The GF(2^8) tables of the ECC: multiply by 2, and the inverse of multiply by 3 (field 0x11D).
struct GfTables {
    std::array<u8, 256> times2{};  ///< x × 2.
    std::array<u8, 256> div3{};    ///< y such that y × 3 = x.
};

/// Builds the GF(2^8) tables.
constexpr GfTables make_gf() noexcept {
    GfTables g{};
    for (u32 i = 0; i < 256; ++i) {
        const u32 j = ((i << 1) ^ ((i & 0x80U) != 0 ? 0x11DU : 0U)) & 0xFFU;
        g.times2[i] = static_cast<u8>(j);
        g.div3[i ^ j] = static_cast<u8>(i);
    }
    return g;
}

constexpr GfTables kGf = make_gf();

/// Computes one parity set (P or Q) over the 2340-byte area from the header.
void ecc_pass(u8* area, u32 major_count, u32 minor_count, u32 major_mult, u32 minor_inc, u32 out) noexcept {
    const u32 size = major_count * minor_count;
    for (u32 major = 0; major < major_count; ++major) {
        u32 index = (major >> 1) * major_mult + (major & 1U);
        u8 a = 0;
        u8 b = 0;
        for (u32 minor = 0; minor < minor_count; ++minor) {
            const u8 v = area[index];
            index += minor_inc;
            if (index >= size) {
                index -= size;
            }
            a = kGf.times2[a ^ v];
            b ^= v;
        }
        a = kGf.div3[kGf.times2[a] ^ b];
        area[out + major] = a;
        area[out + major + major_count] = static_cast<u8>(a ^ b);
    }
}

/// Converts 0 to 99 to BCD.
u8 to_bcd(u32 v) noexcept {
    return static_cast<u8>(((v / 10) << 4) | (v % 10));
}

/// Converts a BCD byte to a number, or 255 when it is not BCD.
u32 from_bcd(u8 b) noexcept {
    if ((b >> 4) > 9 || (b & 15) > 9) {
        return 255;
    }
    return (b >> 4) * 10U + (b & 15U);
}

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

/// Writes a big-endian 16-bit value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 8);
    p[1] = static_cast<u8>(v);
}

/// Writes a big-endian 32-bit value.
void put32(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 24);
    p[1] = static_cast<u8>(v >> 16);
    p[2] = static_cast<u8>(v >> 8);
    p[3] = static_cast<u8>(v);
}

/// Gives a parse error.
Error parse_error(std::string message) {
    return fail(ErrorCode::parse, std::move(message));
}

/// Gives a text field without the padding spaces and zeros at its end.
std::string text_field(const u8* p, usize n) {
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == 0)) {
        --n;
    }
    return {reinterpret_cast<const char*>(p), n};
}

/// Parses a 16-digit label date "YYYYMMDDHHMMSStt". All zeros or a bad value gives no date.
DateTime label_date(const u8* p) noexcept {
    int v[6] = {};
    const int widths[6] = {4, 2, 2, 2, 2, 2};
    int pos = 0;
    for (int f = 0; f < 6; ++f) {
        for (int k = 0; k < widths[f]; ++k, ++pos) {
            if (p[pos] < '0' || p[pos] > '9') {
                return {};
            }
            v[f] = v[f] * 10 + (p[pos] - '0');
        }
    }
    if (v[0] == 0 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31) {
        return {};
    }
    return DateTime{v[0], v[1], v[2], v[3], v[4], v[5], 0};
}

/// Writes a 16-digit label date, or 16 zeros when the date is not set.
void put_label_date(u8* p, const DateTime& d) noexcept {
    if (!d.valid()) {
        std::memset(p, '0', 16);
        return;
    }
    const int v[7] = {d.year, d.month, d.day, d.hour, d.minute, d.second, 0};
    const int widths[7] = {4, 2, 2, 2, 2, 2, 2};
    int pos = 0;
    for (int f = 0; f < 7; ++f) {
        int x = std::clamp(v[f], 0, f == 0 ? 9999 : 99);
        for (int k = widths[f] - 1; k >= 0; --k) {
            p[pos + k] = static_cast<u8>('0' + x % 10);
            x /= 10;
        }
        pos += widths[f];
    }
}

/// Parses a 6-byte record date (years since 1900).
DateTime record_date(const u8* p) noexcept {
    if (p[1] < 1 || p[1] > 12 || p[2] < 1 || p[2] > 31) {
        return {};
    }
    return DateTime{1900 + p[0], p[1], p[2], p[3], p[4], p[5], 0};
}

/// Writes a 6-byte record date. A date that is not set gives zeros.
void put_record_date(u8* p, const DateTime& d) noexcept {
    if (!d.valid()) {
        std::memset(p, 0, 6);
        return;
    }
    p[0] = static_cast<u8>(std::clamp(d.year - 1900, 0, 255));
    p[1] = static_cast<u8>(d.month);
    p[2] = static_cast<u8>(d.day);
    p[3] = static_cast<u8>(d.hour);
    p[4] = static_cast<u8>(d.minute);
    p[5] = static_cast<u8>(d.second);
}

/// Writes text padded with spaces to n bytes. Longer text is cut.
void put_text(u8* p, usize n, std::string_view text) noexcept {
    std::memset(p, ' ', n);
    std::memcpy(p, text.data(), std::min(n, text.size()));
}

/// Reads one raw sector of a source of 2352-byte blocks.
Result<std::array<u8, kCdiRawSector>> read_raw(BlockSource& source, u32 block) {
    std::array<u8, kCdiRawSector> s{};
    if (block >= source.block_count()) {
        return parse_error("A CD-i sector is past the end of the image.");
    }
    if (auto ok = source.read(block, 1, s); !ok.ok()) {
        return ok.error();
    }
    return s;
}

/// Splits a path such as "/A/B" into its names.
std::vector<std::string> split_path(std::string_view path) {
    std::vector<std::string> parts;
    usize i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') {
            ++i;
        }
        const usize j = path.find('/', i);
        const usize end = j == std::string_view::npos ? path.size() : j;
        if (end > i) {
            parts.emplace_back(path.substr(i, end - i));
        }
        i = end;
    }
    return parts;
}

/// Gives the size of a directory record for a name of n bytes.
u32 record_size(usize n) noexcept {
    return static_cast<u32>(43 + n + ((n % 2) == 0 ? 1 : 0));
}

/// Writes a directory record and gives its size.
u32 put_record(u8* p, std::string_view name, u32 block, u32 size, const DateTime& date, u16 attributes,
               u8 file_number) noexcept {
    const u32 len = record_size(name.size());
    std::memset(p, 0, len);
    p[0] = static_cast<u8>(len);
    put32(p + 6, block);
    put32(p + 14, size);
    put_record_date(p + 18, date);
    p[32] = static_cast<u8>(name.size());
    std::memcpy(p + 33, name.data(), name.size());
    u8* q = p + 33 + name.size() + ((name.size() % 2) == 0 ? 1 : 0);
    put32(q, 0);
    put16(q + 4, attributes);
    q[8] = file_number;
    return len;
}

}  // namespace

/// Computes the EDC with the byte table.
u32 cdi_edc(std::span<const u8> bytes) noexcept {
    u32 v = 0;
    for (const u8 b : bytes) {
        v = kEdc[(v ^ b) & 0xFFU] ^ (v >> 8);
    }
    return v;
}

/// Computes P and Q with the header set to zero, then puts the header back.
void cdi_fill_ecc(std::span<u8, kCdiRawSector> sector) noexcept {
    std::array<u8, 4> header{};
    std::memcpy(header.data(), sector.data() + 12, 4);
    std::memset(sector.data() + 12, 0, 4);
    u8* area = sector.data() + 12;
    ecc_pass(area, 86, 24, 2, 86, 2064);
    ecc_pass(area, 52, 43, 86, 88, 2236);
    std::memcpy(sector.data() + 12, header.data(), 4);
}

/// Writes the sync, the BCD header, both subheader copies, the data, the EDC and (Form 1) the ECC.
void cdi_encode_sector(u32 lbn, const CdiSubheader& sub, std::span<const u8> data,
                       std::span<u8, kCdiRawSector> out) noexcept {
    u8* s = out.data();
    std::memset(s, 0, kCdiRawSector);
    std::memcpy(s, kSync.data(), kSync.size());
    const u32 a = lbn + kLeadFrames;
    s[12] = to_bcd(a / 4500);
    s[13] = to_bcd(a / 75 % 60);
    s[14] = to_bcd(a % 75);
    s[15] = 2;
    const u8 sh[4] = {sub.file, sub.channel, sub.submode, sub.coding};
    std::memcpy(s + 16, sh, 4);
    std::memcpy(s + 20, sh, 4);
    const usize n = std::min<usize>(data.size(), sub.data_bytes());
    if (n > 0) {
        std::memcpy(s + 24, data.data(), n);
    }
    if (sub.form2()) {
        const u32 e = cdi_edc(std::span<const u8>(s + 16, 2332));
        for (int k = 0; k < 4; ++k) {
            s[2348 + k] = static_cast<u8>(e >> (8 * k));
        }
    } else {
        const u32 e = cdi_edc(std::span<const u8>(s + 16, 2056));
        for (int k = 0; k < 4; ++k) {
            s[2072 + k] = static_cast<u8>(e >> (8 * k));
        }
        cdi_fill_ecc(out);
    }
}

/// Gives the first subheader copy.
CdiSubheader cdi_subheader(std::span<const u8, kCdiRawSector> sector) noexcept {
    return CdiSubheader{sector[16], sector[17], sector[18], sector[19]};
}

/// Checks the sync, the address, the subheader copies, the EDC and (Form 1) the ECC.
CdiSectorState cdi_check_sector(u32 lbn, std::span<const u8, kCdiRawSector> sector) noexcept {
    const u8* s = sector.data();
    if (std::memcmp(s, kSync.data(), kSync.size()) != 0) {
        return CdiSectorState::bad_sync;
    }
    const u32 a = from_bcd(s[12]) * 4500 + from_bcd(s[13]) * 75 + from_bcd(s[14]);
    if (a != lbn + kLeadFrames || s[15] != 2) {
        return CdiSectorState::bad_address;
    }
    if (std::memcmp(s + 16, s + 20, 4) != 0) {
        return CdiSectorState::bad_subheader;
    }
    auto le32 = [](const u8* p) {
        return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
               (static_cast<u32>(p[3]) << 24);
    };
    if ((s[18] & cdi_submode::form2) != 0) {
        const u32 stored = le32(s + 2348);
        if (stored != 0 && stored != cdi_edc(std::span<const u8>(s + 16, 2332))) {
            return CdiSectorState::bad_edc;
        }
        return CdiSectorState::ok;
    }
    if (le32(s + 2072) != cdi_edc(std::span<const u8>(s + 16, 2056))) {
        return CdiSectorState::bad_edc;
    }
    std::array<u8, kCdiRawSector> copy{};
    std::memcpy(copy.data(), s, kCdiRawSector);
    cdi_fill_ecc(copy);
    if (std::memcmp(copy.data() + 2076, s + 2076, kCdiRawSector - 2076) != 0) {
        return CdiSectorState::bad_ecc;
    }
    return CdiSectorState::ok;
}

// ---- reader ---------------------------------------------------------------------------------

/// Looks for the label record at block 16.
bool has_cdi(BlockSource& source) {
    if (source.block_size() != kCdiRawSector) {
        return false;
    }
    auto raw = read_raw(source, kCdiLabelBlock);
    if (!raw.ok()) {
        return false;
    }
    const u8* s = raw.value().data();
    const u8* r = s + 24;
    return (s[18] & cdi_submode::form2) == 0 && (r[0] == 1 || r[0] == 2) && std::memcmp(r + 1, "CD-I ", 5) == 0 &&
           std::memcmp(r + 8, "CD-RTOS", 7) == 0;
}

/// Reads the label records to the terminator, then the path table.
Result<CdiVolume> open_cdi(BlockSource& source, const CdiReadLimits& limits) {
    if (source.block_size() != kCdiRawSector) {
        return fail(ErrorCode::invalid_argument, "A CD-i source must have 2352-byte blocks.");
    }
    if (!has_cdi(source)) {
        return parse_error("The image has no CD-i disc label.");
    }
    CdiVolume v(source, limits);
    bool have_fsvd = false;
    u32 block = kCdiLabelBlock;
    for (;; ++block) {
        if (block > kCdiLabelBlock + 64) {
            return parse_error("The CD-i disc label has no terminator.");
        }
        auto raw = read_raw(source, block);
        if (!raw.ok()) {
            return raw.error();
        }
        const u8* r = raw.value().data() + 24;
        if (std::memcmp(r + 1, "CD-I ", 5) != 0) {
            return parse_error("A CD-i disc label record has no \"CD-I \".");
        }
        if (r[0] == 255) {
            break;
        }
        if ((r[0] == 1 || r[0] == 2) && !have_fsvd) {
            have_fsvd = true;
            CdiLabel& l = v.label_;
            l.record_type = r[0];
            l.system = text_field(r + 8, 32);
            l.volume = text_field(r + 40, 32);
            l.volume_blocks = be32(r + 84);
            l.album_size = be16(r + 122);
            l.album_sequence = be16(r + 126);
            l.path_table_bytes = be32(r + 136);
            l.path_table_block = be32(r + 148);
            l.album = text_field(r + 190, 128);
            l.publisher = text_field(r + 318, 128);
            l.preparer = text_field(r + 446, 128);
            l.application = text_field(r + 574, 128);
            l.copyright_file = text_field(r + 702, 32);
            l.abstract_file = text_field(r + 739, 32);
            l.bibliographic_file = text_field(r + 776, 32);
            l.created = label_date(r + 813);
            l.modified = label_date(r + 830);
            l.expires = label_date(r + 847);
            l.effective = label_date(r + 864);
            if (be16(r + 130) != kCdiForm1Bytes) {
                return parse_error("The CD-i logical block size is not 2048.");
            }
        }
    }
    if (!have_fsvd) {
        return parse_error("The CD-i disc label has no volume descriptor.");
    }
    v.label_.label_blocks = block - kCdiLabelBlock + 1;

    // Path table.
    const u32 pt_bytes = v.label_.path_table_bytes;
    if (pt_bytes < 10 || pt_bytes > limits.max_path_table_bytes) {
        return parse_error("The CD-i path table size is not valid.");
    }
    std::vector<u8> pt;
    pt.reserve(pt_bytes);
    for (u32 b = v.label_.path_table_block; pt.size() < pt_bytes; ++b) {
        auto raw = read_raw(source, b);
        if (!raw.ok()) {
            return raw.error();
        }
        const u8* d = raw.value().data() + 24;
        pt.insert(pt.end(), d, d + kCdiForm1Bytes);
    }
    pt.resize(pt_bytes);
    usize o = 0;
    while (o + 8 <= pt.size()) {
        const u8 n = pt[o];
        if (n == 0 || o + 8 + n > pt.size()) {
            v.damaged_ = true;
            break;
        }
        const u32 dir_block = be32(&pt[o + 2]);
        const u16 parent = be16(&pt[o + 6]);
        const std::string name(reinterpret_cast<const char*>(&pt[o + 8]), n);
        if (v.folders_.empty()) {
            v.folders_.emplace_back("/");
            v.root_block_ = dir_block;
        } else if (parent < 1 || parent > v.folders_.size()) {
            v.damaged_ = true;
        } else {
            const std::string& up = v.folders_[parent - 1U];
            v.folders_.push_back(up == "/" ? "/" + name : up + "/" + name);
        }
        if (v.folder_blocks_.size() < v.folders_.size()) {
            v.folder_blocks_.push_back(dir_block);
        }
        o += 8U + n + (n % 2U);
    }
    if (v.folders_.empty()) {
        return parse_error("The CD-i path table is empty.");
    }
    return v;
}

/// Reads the records of a folder block by block, to the sector with EOF.
Result<std::vector<CdiEntry>> CdiVolume::read_folder(u32 block) {
    std::vector<CdiEntry> out;
    u32 bytes = 0;
    for (u32 b = block;; ++b) {
        auto raw = read_raw(*source_, b);
        if (!raw.ok()) {
            return raw.error();
        }
        const u8* s = raw.value().data();
        const u8* d = s + 24;
        usize o = 0;
        while (o < kCdiForm1Bytes && d[o] != 0) {
            const u8 len = d[o];
            if (len < 44 || o + len > kCdiForm1Bytes) {
                damaged_ = true;
                break;
            }
            const u8* r = d + o;
            const u8 n = r[32];
            const usize q = 33U + n + ((n % 2U) == 0 ? 1U : 0U);
            if (q + 10 > len) {
                damaged_ = true;
                break;
            }
            CdiEntry e;
            e.name.assign(reinterpret_cast<const char*>(r + 33), n);
            e.block = be32(r + 6);
            e.size = be32(r + 14);
            e.modified = record_date(r + 18);
            e.hidden = (r[25] & 1U) != 0;
            e.interleave_in = r[26];
            e.interleave_out = r[27];
            e.attributes = be16(r + q + 4);
            e.file_number = r[q + 8];
            e.folder = (e.attributes & cdi_attr::directory) != 0;
            out.push_back(std::move(e));
            o += len;
        }
        bytes += kCdiForm1Bytes;
        if ((s[18] & cdi_submode::eof) != 0) {
            break;
        }
        if (bytes >= limits_.max_folder_bytes) {
            damaged_ = true;
            break;
        }
    }
    return out;
}

/// Lists a folder without its self and parent records.
Result<std::vector<CdiEntry>> CdiVolume::list(std::string_view path) {
    u32 block = root_block_;
    if (!split_path(path).empty()) {
        auto e = find(path);
        if (!e.ok()) {
            return e.error();
        }
        if (!e.value().folder) {
            return fail(ErrorCode::invalid_argument, "The CD-i path is not a folder.");
        }
        block = e.value().block;
    }
    auto all = read_folder(block);
    if (!all.ok()) {
        return all.error();
    }
    auto entries = std::move(all).value();
    if (entries.size() < 2) {
        damaged_ = true;
        return std::vector<CdiEntry>{};
    }
    entries.erase(entries.begin(), entries.begin() + 2);
    return entries;
}

/// Follows the names of the path from the root.
Result<CdiEntry> CdiVolume::find(std::string_view path) {
    const auto parts = split_path(path);
    if (parts.empty() || parts.size() > limits_.max_depth) {
        return fail(ErrorCode::not_found, "The CD-i path names no entry.");
    }
    u32 block = root_block_;
    CdiEntry found;
    for (usize i = 0; i < parts.size(); ++i) {
        auto all = read_folder(block);
        if (!all.ok()) {
            return all.error();
        }
        const auto& entries = all.value();
        bool hit = false;
        for (usize k = 2; k < entries.size(); ++k) {
            if (entries[k].name == parts[i]) {
                found = entries[k];
                hit = true;
                break;
            }
        }
        if (!hit || (i + 1 < parts.size() && !found.folder)) {
            return fail(ErrorCode::not_found, "The CD-i path names no entry.");
        }
        block = found.block;
    }
    return found;
}

/// Visits the folders breadth first, and skips a folder that it saw before.
Result<void> CdiVolume::walk(const std::function<bool(const std::string&, const CdiEntry&)>& visit) {
    std::set<u32> seen{root_block_};
    struct Item {
        std::string path;
        u32 block;
        u32 depth;
    };
    std::deque<Item> todo{{"", root_block_, 0}};
    while (!todo.empty()) {
        const Item it = todo.front();
        todo.pop_front();
        auto all = read_folder(it.block);
        if (!all.ok()) {
            return all.error();
        }
        const auto& entries = all.value();
        for (usize k = 2; k < entries.size(); ++k) {
            const auto& e = entries[k];
            const std::string p = it.path + "/" + e.name;
            if (!visit(p, e)) {
                return {};
            }
            if (e.folder) {
                if (it.depth + 1 >= limits_.max_depth || !seen.insert(e.block).second) {
                    damaged_ = true;
                    continue;
                }
                todo.push_back({p, e.block, it.depth + 1});
            }
        }
    }
    return {};
}

/// Collects the sectors with the file number of the entry.
Result<std::vector<CdiSector>> CdiVolume::read_sectors(const CdiEntry& entry) {
    std::vector<CdiSector> out;
    const u32 wanted = std::max<u32>(1, (entry.size + kCdiForm1Bytes - 1) / kCdiForm1Bytes);
    const u64 end = source_->block_count();
    for (u64 b = entry.block; b < end && out.size() < wanted; ++b) {
        auto raw = read_raw(*source_, static_cast<u32>(b));
        if (!raw.ok()) {
            return raw.error();
        }
        const auto& s = raw.value();
        const CdiSubheader sub = cdi_subheader(s);
        if (entry.file_number != 0 && sub.file != entry.file_number) {
            continue;
        }
        CdiSector sec;
        sec.block = static_cast<u32>(b);
        sec.sub = sub;
        sec.data.assign(s.data() + 24, s.data() + 24 + sub.data_bytes());
        out.push_back(std::move(sec));
        if ((sub.submode & cdi_submode::eof) != 0) {
            break;
        }
    }
    return out;
}

/// Joins the Form 1 data of the file and cuts it to the size.
Result<std::vector<u8>> CdiVolume::read(const CdiEntry& entry) {
    auto sectors = read_sectors(entry);
    if (!sectors.ok()) {
        return sectors.error();
    }
    std::vector<u8> out;
    out.reserve(entry.size);
    for (const auto& s : sectors.value()) {
        if (!s.sub.form2()) {
            out.insert(out.end(), s.data.begin(), s.data.end());
        }
    }
    if (out.size() > entry.size) {
        out.resize(entry.size);
    }
    return out;
}

// ---- builder --------------------------------------------------------------------------------

/// Makes the root folder.
CdiBuilder::CdiBuilder() {
    Node root;
    root.folder = true;
    nodes_.push_back(std::move(root));
}

/// Checks the length and the characters of a name.
bool CdiBuilder::valid_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > kCdiMaxName) {
        return false;
    }
    bool alnum = false;
    for (const char c : name) {
        const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!letter && c != '_' && c != '.' && c != '$') {
            return false;
        }
        alnum = alnum || letter;
    }
    return alnum;
}

/// Adds missing parent folders and gives the parent and the last name, or the existing entry and an empty name.
Result<std::pair<usize, std::string>> CdiBuilder::parent_of(std::string_view path, const DateTime& modified) {
    auto parts = split_path(path);
    if (parts.empty()) {
        return fail(ErrorCode::invalid_argument, "A CD-i path needs a name.");
    }
    usize at = 0;
    for (usize i = 0; i + 1 < parts.size(); ++i) {
        if (!valid_name(parts[i])) {
            return fail(ErrorCode::invalid_argument, "\"" + parts[i] + "\" is not a legal CD-i name.");
        }
        usize next = 0;
        for (const usize c : nodes_[at].children) {
            if (nodes_[c].name == parts[i]) {
                next = c;
            }
        }
        if (next == 0) {
            Node f;
            f.name = parts[i];
            f.folder = true;
            f.modified = modified;
            f.attributes = cdi_attr::read_all;
            f.parent = at;
            nodes_.push_back(std::move(f));
            next = nodes_.size() - 1;
            nodes_[at].children.push_back(next);
        } else if (!nodes_[next].folder) {
            return fail(ErrorCode::conflict, "\"" + parts[i] + "\" is a file, not a folder.");
        }
        at = next;
    }
    if (!valid_name(parts.back())) {
        return fail(ErrorCode::invalid_argument, "\"" + parts.back() + "\" is not a legal CD-i name.");
    }
    for (const usize c : nodes_[at].children) {
        if (nodes_[c].name == parts.back()) {
            return std::pair<usize, std::string>{c, std::string{}};
        }
    }
    return std::pair<usize, std::string>{at, parts.back()};
}

/// Adds a folder, or changes the date of an existing folder.
Result<void> CdiBuilder::add_folder(std::string_view path, const DateTime& modified) {
    auto p = parent_of(path, modified);
    if (!p.ok()) {
        return p.error();
    }
    auto [at, name] = p.value();
    if (name.empty()) {
        if (!nodes_[at].folder) {
            return fail(ErrorCode::conflict, "A file has this path.");
        }
        nodes_[at].modified = modified;
        return {};
    }
    Node f;
    f.name = name;
    f.folder = true;
    f.modified = modified;
    f.attributes = cdi_attr::read_all;
    f.parent = at;
    nodes_.push_back(std::move(f));
    nodes_[at].children.push_back(nodes_.size() - 1);
    return {};
}

/// Adds a Form 1 file.
Result<void> CdiBuilder::add_file(std::string_view path, u64 size, const DateTime& modified, FileReader read,
                                  u16 attributes) {
    if (size > 0xFFFFFFFFULL) {
        return fail(ErrorCode::invalid_argument, "A CD-i file must be smaller than 4 GiB.");
    }
    auto p = parent_of(path, modified);
    if (!p.ok()) {
        return p.error();
    }
    auto [at, name] = p.value();
    if (name.empty()) {
        return fail(ErrorCode::conflict, "The CD-i path is already in the builder.");
    }
    Node f;
    f.name = name;
    f.modified = modified;
    f.attributes = static_cast<u16>(attributes & ~cdi_attr::directory);
    f.size = size;
    f.read = std::move(read);
    f.parent = at;
    nodes_.push_back(std::move(f));
    nodes_[at].children.push_back(nodes_.size() - 1);
    return {};
}

/// Adds a real-time file after a check of its sectors.
Result<void> CdiBuilder::add_realtime_file(std::string_view path, CdiRealtimeFile sectors, u8 file_number,
                                           const DateTime& modified, u16 attributes) {
    if (sectors.subheaders.empty() || sectors.subheaders.size() != sectors.data.size()) {
        return fail(ErrorCode::invalid_argument, "A real-time file needs one subheader for each sector.");
    }
    if (file_number == 0) {
        return fail(ErrorCode::invalid_argument, "A real-time file needs a file number from 1 to 255.");
    }
    for (usize i = 0; i < sectors.data.size(); ++i) {
        if (sectors.data[i].size() > sectors.subheaders[i].data_bytes()) {
            return fail(ErrorCode::invalid_argument, "A real-time sector has more data than its form holds.");
        }
    }
    auto p = parent_of(path, modified);
    if (!p.ok()) {
        return p.error();
    }
    auto [at, name] = p.value();
    if (name.empty()) {
        return fail(ErrorCode::conflict, "The CD-i path is already in the builder.");
    }
    Node f;
    f.name = name;
    f.modified = modified;
    f.attributes = static_cast<u16>(attributes & ~cdi_attr::directory);
    f.realtime = true;
    f.rt = std::move(sectors);
    f.file_number = file_number;
    f.parent = at;
    nodes_.push_back(std::move(f));
    nodes_[at].children.push_back(nodes_.size() - 1);
    return {};
}

/// Lays out the path table, the folders and the files, then writes every sector in order.
Result<CdiBuildResult> CdiBuilder::build(BlockSink& sink, const CdiBuildOptions& options) {
    if (sink.block_size() != kCdiRawSector) {
        return fail(ErrorCode::invalid_argument, "A CD-i build needs a sink of 2352-byte blocks.");
    }
    // Folders in path table order: breadth first, children sorted by name bytes.
    for (auto& n : nodes_) {
        std::sort(n.children.begin(), n.children.end(),
                  [this](usize a, usize b) { return nodes_[a].name < nodes_[b].name; });
    }
    std::vector<usize> folders{0};
    for (usize i = 0; i < folders.size(); ++i) {
        for (const usize c : nodes_[folders[i]].children) {
            if (nodes_[c].folder) {
                folders.push_back(c);
            }
        }
    }
    std::vector<u32> folder_number(nodes_.size(), 0);
    for (usize i = 0; i < folders.size(); ++i) {
        folder_number[folders[i]] = static_cast<u32>(i + 1);
    }

    // The path table.
    std::vector<u8> pt;
    auto pt_entry_size = [](usize n) { return 8 + n + (n % 2); };
    usize pt_bytes = 0;
    for (const usize f : folders) {
        pt_bytes += pt_entry_size(f == 0 ? 1 : nodes_[f].name.size());
    }
    const u32 pt_blocks = static_cast<u32>((pt_bytes + kCdiForm1Bytes - 1) / kCdiForm1Bytes);

    // Folder sizes: records do not cross a block.
    auto folder_layout = [this](usize f) {
        u32 blocks = 1;
        u32 used = 0;
        auto add = [&](u32 len) {
            if (used + len > kCdiForm1Bytes) {
                ++blocks;
                used = 0;
            }
            used += len;
        };
        add(record_size(1));
        add(record_size(1));
        for (const usize c : nodes_[f].children) {
            add(record_size(nodes_[c].name.size()));
        }
        return std::pair<u32, u32>{blocks, (blocks - 1) * kCdiForm1Bytes + used};
    };

    u32 next = kCdiLabelBlock + 2 + kCdiMessageSectors;
    const u32 pt_block = next;
    next += pt_blocks;
    for (const usize f : folders) {
        auto [blocks, bytes] = folder_layout(f);
        nodes_[f].block = next;
        nodes_[f].blocks = blocks;
        nodes_[f].bytes = bytes;
        next += blocks;
    }
    u32 files = 0;
    // Files in folder order.
    for (const usize f : folders) {
        for (const usize c : nodes_[f].children) {
            Node& n = nodes_[c];
            if (n.folder) {
                continue;
            }
            ++files;
            n.block = next;
            if (n.realtime) {
                n.blocks = static_cast<u32>(n.rt.subheaders.size());
                n.bytes = n.blocks * kCdiForm1Bytes;
            } else {
                n.blocks = std::max<u32>(1, static_cast<u32>((n.size + kCdiForm1Bytes - 1) / kCdiForm1Bytes));
                n.bytes = static_cast<u32>(n.size);
            }
            next += n.blocks;
        }
    }
    const u32 volume_blocks = next;

    // Write sectors in order through a small batch buffer.
    std::vector<u8> batch;
    u32 batch_first = 0;
    constexpr u32 kBatch = 64;
    u32 at = 0;
    auto flush = [&]() -> Result<void> {
        if (batch.empty()) {
            return {};
        }
        auto ok = sink.write(batch_first, batch);
        batch.clear();
        batch_first = at;
        return ok;
    };
    auto emit = [&](const CdiSubheader& sub, std::span<const u8> data) -> Result<void> {
        const usize off = batch.size();
        batch.resize(off + kCdiRawSector);
        cdi_encode_sector(at, sub, data, std::span<u8, kCdiRawSector>(batch.data() + off, kCdiRawSector));
        ++at;
        if (batch.size() >= kBatch * kCdiRawSector) {
            return flush();
        }
        return {};
    };
#define DC_CDI_TRY(expr)                \
    if (auto ok_ = (expr); !ok_.ok()) { \
        return ok_.error();             \
    }

    for (u32 i = 0; i < kCdiLabelBlock; ++i) {
        DC_CDI_TRY(emit(kCdiMessage, {}));
    }
    {
        std::array<u8, kCdiForm1Bytes> r{};
        r[0] = 1;
        std::memcpy(&r[1], "CD-I ", 5);
        r[6] = 1;
        put_text(&r[8], 32, "CD-RTOS");
        put_text(&r[40], 32, options.header.label);
        put32(&r[84], volume_blocks);
        put16(&r[122], options.album_size);
        put16(&r[126], options.album_sequence);
        put16(&r[130], kCdiForm1Bytes);
        put32(&r[136], static_cast<u32>(pt_bytes));
        put32(&r[148], pt_block);
        put_text(&r[190], 128, options.album.empty() ? options.header.label : options.album);
        put_text(&r[318], 128, options.header.publisher);
        put_text(&r[446], 128, options.header.preparer);
        put_text(&r[574], 128, options.application);
        put_text(&r[702], 32, options.header.copyright_file);
        put_text(&r[739], 32, options.header.abstract_file);
        put_text(&r[776], 32, options.header.bibliographic_file);
        put_label_date(&r[813], options.header.created);
        put_label_date(&r[830], options.header.modified);
        put_label_date(&r[847], options.header.expires);
        put_label_date(&r[864], options.header.effective);
        r[881] = 1;
        DC_CDI_TRY(emit(CdiSubheader{0, 0, cdi_submode::data | cdi_submode::eor, 0}, r));
        std::array<u8, kCdiForm1Bytes> t{};
        t[0] = 255;
        std::memcpy(&t[1], "CD-I ", 5);
        t[6] = 1;
        DC_CDI_TRY(emit(CdiSubheader{0, 0, cdi_submode::data | cdi_submode::eor | cdi_submode::eof, 0}, t));
    }
    for (u32 i = 0; i < kCdiMessageSectors; ++i) {
        DC_CDI_TRY(emit(kCdiMessage, {}));
    }

    // Data sectors of a block run: the last one gets EOR and EOF.
    auto emit_run = [&](const std::vector<u8>& bytes, u32 blocks, u8 file) -> Result<void> {
        for (u32 b = 0; b < blocks; ++b) {
            const usize off = static_cast<usize>(b) * kCdiForm1Bytes;
            const usize n = off < bytes.size() ? std::min<usize>(kCdiForm1Bytes, bytes.size() - off) : 0;
            const u8 sub =
                static_cast<u8>(cdi_submode::data | (b + 1 == blocks ? cdi_submode::eor | cdi_submode::eof : 0));
            if (auto ok = emit(CdiSubheader{file, 0, sub, 0}, std::span<const u8>(bytes.data() + off, n)); !ok.ok()) {
                return ok;
            }
        }
        return {};
    };

    pt.reserve(pt_bytes);
    for (const usize f : folders) {
        const std::string name = f == 0 ? std::string(1, '\0') : nodes_[f].name;
        const usize base = pt.size();
        pt.resize(base + pt_entry_size(name.size()), 0);
        pt[base] = static_cast<u8>(name.size());
        put32(&pt[base + 2], nodes_[f].block);
        put16(&pt[base + 6], f == 0 ? 1 : folder_number[nodes_[f].parent]);
        std::memcpy(&pt[base + 8], name.data(), name.size());
    }
    DC_CDI_TRY(emit_run(pt, pt_blocks, 0));

    for (const usize f : folders) {
        const Node& d = nodes_[f];
        std::vector<u8> bytes(static_cast<usize>(d.blocks) * kCdiForm1Bytes, 0);
        usize block_off = 0;
        usize used = 0;
        auto add = [&](std::string_view name, const Node& n, bool folder) {
            const u32 len = record_size(name.size());
            if (used + len > kCdiForm1Bytes) {
                block_off += kCdiForm1Bytes;
                used = 0;
            }
            put_record(&bytes[block_off + used], name, n.block, n.bytes, n.modified,
                       static_cast<u16>(n.attributes | (folder ? cdi_attr::directory : 0)), n.file_number);
            used += len;
        };
        const Node& self = d;
        Node self_attr = Node{};
        self_attr.block = self.block;
        self_attr.bytes = self.bytes;
        self_attr.modified = self.modified;
        self_attr.attributes = cdi_attr::read_all;
        add(std::string_view("\0", 1), self_attr, true);
        if (f == 0) {
            add(std::string_view("\0", 1), self_attr, true);  // The root's parent record is a copy of itself.
        } else {
            const Node& up = nodes_[d.parent];
            Node up_attr = Node{};
            up_attr.block = up.block;
            up_attr.bytes = up.bytes;
            up_attr.modified = up.modified;
            up_attr.attributes = cdi_attr::read_all;
            add(std::string_view("\1", 1), up_attr, true);
        }
        for (const usize c : d.children) {
            add(nodes_[c].name, nodes_[c], nodes_[c].folder);
        }
        DC_CDI_TRY(emit_run(bytes, d.blocks, 0));
    }

    for (const usize f : folders) {
        for (const usize c : nodes_[f].children) {
            Node& n = nodes_[c];
            if (n.folder) {
                continue;
            }
            if (n.realtime) {
                for (usize i = 0; i < n.rt.subheaders.size(); ++i) {
                    CdiSubheader sub = n.rt.subheaders[i];
                    sub.file = n.file_number;
                    if (i + 1 == n.rt.subheaders.size()) {
                        sub.submode = static_cast<u8>(sub.submode | cdi_submode::eof | cdi_submode::eor);
                    }
                    DC_CDI_TRY(emit(sub, n.rt.data[i]));
                }
                continue;
            }
            std::vector<u8> chunk(kCdiForm1Bytes);
            for (u32 b = 0; b < n.blocks; ++b) {
                const u64 off = static_cast<u64>(b) * kCdiForm1Bytes;
                const usize len = off < n.size ? static_cast<usize>(std::min<u64>(kCdiForm1Bytes, n.size - off)) : 0;
                if (len > 0) {
                    DC_CDI_TRY(n.read(off, std::span<u8>(chunk.data(), len)));
                }
                const u8 sub =
                    static_cast<u8>(cdi_submode::data | (b + 1 == n.blocks ? cdi_submode::eor | cdi_submode::eof : 0));
                DC_CDI_TRY(emit(CdiSubheader{n.file_number, 0, sub, 0}, std::span<const u8>(chunk.data(), len)));
            }
        }
    }
    // Pad with empty sectors first, so that the message sectors come right before any CD-DA track.
    while (at + options.tail_message_blocks < options.min_track_blocks) {
        DC_CDI_TRY(emit(CdiSubheader{0, 0, cdi_submode::form2, 0}, {}));
    }
    for (u32 i = 0; i < options.tail_message_blocks; ++i) {
        DC_CDI_TRY(emit(kCdiMessage, {}));
    }
    DC_CDI_TRY(flush());
#undef DC_CDI_TRY

    CdiBuildResult res;
    res.blocks = at;
    res.volume_blocks = volume_blocks;
    res.files = files;
    res.folders = static_cast<u32>(folders.size() - 1);
    return res;
}

}  // namespace dc::fs

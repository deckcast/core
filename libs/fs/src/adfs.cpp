// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/adfs.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <optional>
#include <set>

namespace dc::fs {
namespace {

/// The bytes of an old map sector and of the unit of an old map start sector.
constexpr u64 kSmall = 256;
/// The bytes of a directory on a disk with 256-byte sectors.
constexpr u32 kSmallDir = 0x500;
/// The bytes of a directory on a disk with 1024-byte sectors.
constexpr u32 kLargeDir = 0x800;
/// The bytes of a directory entry.
constexpr usize kEntryBytes = 26;
/// The bytes of a name in a directory entry.
constexpr usize kNameBytes = 10;
/// The bits of the disc record in zone 0 of a new map (60 bytes).
constexpr u32 kRecordBits = 480;
/// The bits of the header of a zone (4 bytes).
constexpr u32 kZoneHeaderBits = 32;
/// The offset of the boot block of a hard disk or of a floppy disk with more than one zone.
constexpr u64 kBootBlock = 0xC00;
/// The offset of the disc record in the boot block.
constexpr u64 kBootRecord = 0x1C0;
/// The deepest folder that the reader follows.
constexpr u32 kMaxDepth = 32;
/// The days from 1 January 1900 to 1 January 1970.
constexpr s64 kDays1900To1970 = 25567;

/// Reads a little-endian value of 16 bits.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Reads a little-endian value of 24 bits.
u32 le24(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U);
}

/// Reads a little-endian value of 32 bits.
u32 le32(const u8* p) noexcept {
    return le24(p) | (u32{p[3]} << 24U);
}

/// Writes a little-endian value of n bytes.
void put_le(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives the check byte of an old map sector: from a start value (255 in the mdfs.net notes, 0 in the RISC OS
/// manual), add the bytes 254 down to 0, each with the carry of the addition before it.
u8 old_map_sum(const u8* sector, u32 start = 255) noexcept {
    u32 sum = start;
    for (int i = 254; i >= 0; --i) {
        if (sum > 255) {
            sum = (sum + 1) & 255U;
        }
        sum += sector[i];
    }
    return static_cast<u8>(sum & 255U);
}

/// Gives the check byte of a zone of a new map: the words added with carry from the last to the first, without the
/// old check byte, then folded to 8 bits.
u8 zone_sum(const u8* zone, usize bytes) noexcept {
    u64 sum = 0;
    u32 carry = 0;
    for (usize at = bytes; at >= 4; at -= 4) {
        const u64 t = (sum & 0xFFFFFFFFU) + le32(zone + at - 4) + carry;
        carry = static_cast<u32>(t >> 32U);
        sum = t & 0xFFFFFFFFU;
    }
    u32 s = static_cast<u32>(sum) - zone[0];
    s ^= s >> 16U;
    s ^= s >> 8U;
    return static_cast<u8>(s & 0xFFU);
}

/// Rotates a value 13 bits to the right.
u32 ror13(u32 v) noexcept {
    return (v >> 13U) | (v << 19U);
}

/// Gives the check byte of a directory: the words and bytes of the entries up to the end mark, then the tail
/// without its last word, each mixed in with an XOR after a rotation of 13 bits, folded to 8 bits.
u8 dir_sum(const u8* dir, usize dir_bytes, usize end_of_entries) noexcept {
    u32 r = 0;
    usize at = 0;
    const usize words = end_of_entries & ~usize{3};
    for (; at < words; at += 4) {
        r = le32(dir + at) ^ ror13(r);
    }
    for (; at < end_of_entries; ++at) {
        r = dir[at] ^ ror13(r);
    }
    at = dir_bytes == kLargeDir ? kLargeDir - 40 : kSmallDir - 52;  // The first byte after the last mark.
    for (; (at & 3U) != 0; ++at) {
        r = dir[at] ^ ror13(r);
    }
    for (; at < dir_bytes - 4; at += 4) {
        r = le32(dir + at) ^ ror13(r);
    }
    r ^= r >> 16U;
    r ^= r >> 8U;
    return static_cast<u8>(r & 0xFFU);
}

/// Gives the offset of the end mark (the first entry that starts with 00h, or the last mark) of a directory.
usize end_of_entries(const u8* dir, u32 dir_bytes) noexcept {
    const usize count = dir_bytes == kLargeDir ? 77 : 47;
    usize at = 5;
    for (usize i = 0; i < count && dir[at] != 0; ++i) {
        at += kEntryBytes;
    }
    return at;
}

/// Tells if a directory has the same sequence number and "Hugo" or "Nick" at its start and its end.
bool dir_ok(std::span<const u8> d) noexcept {
    const usize n = d.size();
    const bool hugo = std::equal(d.begin() + 1, d.begin() + 5, "Hugo");
    const bool nick = std::equal(d.begin() + 1, d.begin() + 5, "Nick");
    return (hugo || nick) && std::equal(d.begin(), d.begin() + 5, d.begin() + static_cast<std::ptrdiff_t>(n - 6));
}

/// Adds a code point below 256 (Latin-1) to UTF-8 text.
void add_latin1(std::string& out, u8 c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else {
        out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    }
}

/// Gives a name of up to n bytes that ends at 0Dh, 00h or another control byte, with "/" given as ".". mask takes bit 7
/// away in the directories that keep the access bits there.
std::string adfs_name(const u8* p, usize n, u8 mask) {
    std::string out;
    for (usize i = 0; i < n; ++i) {
        const u8 c = p[i] & mask;
        if (c < 0x20 || c == 0x7F) {
            break;
        }
        add_latin1(out, c == '/' ? u8{'.'} : c);
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Gives the date of a count of centiseconds from 1 January 1900 (UTC).
DateTime date_of(u64 centiseconds) {
    const s64 seconds = static_cast<s64>(centiseconds / 100);
    const s64 z = seconds / 86400 - kDays1900To1970 + 719468;  // Days from 1 March of year 0.
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    const s64 year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    const s64 rest = seconds % 86400;
    return DateTime{static_cast<int>(year),
                    static_cast<int>(month),
                    static_cast<int>(day),
                    static_cast<int>(rest / 3600),
                    static_cast<int>(rest / 60 % 60),
                    static_cast<int>(rest % 60),
                    0};
}

/// Tells if two names are the same when case is ignored.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// Adds a piece of data to extents, and joins it to the last extent when they touch.
void add_extent(std::vector<Extent>& extents, u64 at, u64 length) {
    if (!extents.empty() && extents.back().block + extents.back().length == at) {
        extents.back().length += length;
        return;
    }
    extents.push_back({at, length});
}

/// The disc record of a new map.
struct DiscRecord {
    u32 log2_sector{0};  ///< log2 of the sector bytes.
    u32 id_bits{0};      ///< The bits of an ID field.
    u32 log2_bpmb{0};    ///< log2 of the bytes for each map bit.
    u32 zones{0};        ///< The zones of the map.
    u32 zone_spare{0};   ///< The bits at the end of each zone that are not used.
    u32 root{0};         ///< The disc address of the root directory.
    u64 disk_bytes{0};   ///< The size of the disk.
    u16 disk_id{0};      ///< The disk identifier.
    u8 boot{0};          ///< The boot option.
    u32 log2_share{0};   ///< log2 of the sectors of a sharing unit.
    std::string name;    ///< The disk name.

    /// Reads a disc record of 60 bytes.
    static std::optional<DiscRecord> parse(const u8* p) {
        DiscRecord r;
        r.log2_sector = p[0];
        r.id_bits = p[4];
        r.log2_bpmb = p[5];
        r.boot = p[7];
        r.zones = p[9] | (u32{p[42]} << 8U);
        r.zone_spare = le16(p + 10);
        r.root = le32(p + 12);
        r.disk_bytes = le32(p + 16) | (u64{le32(p + 36)} << 32U);
        r.disk_id = static_cast<u16>(le16(p + 20));
        r.name = adfs_name(p + 22, 10, 0xFF);
        r.log2_share = p[40];
        if (r.log2_sector < 8 || r.log2_sector > 12 || r.id_bits < 8 || r.id_bits > 24 || r.log2_bpmb > 16 ||
            r.zones == 0 || r.zones > 4096 || r.zone_spare >= (8U << r.log2_sector) - kZoneHeaderBits - kRecordBits ||
            r.disk_bytes == 0 || r.log2_share > 15) {
            return std::nullopt;
        }
        return r;
    }
};

/// One piece of an object of a new map.
struct Fragment {
    u32 zone{0};    ///< The zone of the map.
    u64 at{0};      ///< The byte offset on the disk.
    u64 length{0};  ///< The bytes.
};

}  // namespace

/// Reads the structures of an ADFS image: the map, the directories and the extents of the files.
struct AdfsReader {
    BlockSource& source;                           ///< The image.
    u64 bytes{0};                                  ///< The bytes of the image.
    bool new_map{false};                           ///< The volume has a new map.
    u32 dir_bytes{0};                              ///< The bytes of a directory.
    u32 root{0};                                   ///< The disc address of the root directory.
    DiscRecord record{};                           ///< The disc record of a new map.
    bool header_gap{true};                         ///< The zone headers of zones 1 and later take disc space.
    std::map<u32, std::vector<Fragment>> parts{};  ///< The fragments of each file number, in zone order.

    /// Reads bytes of the image.
    [[nodiscard]] Result<void> read(u64 at, std::span<u8> out) const {
        if (at + out.size() > bytes) {
            return fail(ErrorCode::parse, "A part of the ADFS disk is past the end of the image");
        }
        return source.read_bytes(at, out);
    }

    /// Gives the bits of a zone that the map uses (the rest is spare).
    [[nodiscard]] u32 zone_bits() const noexcept { return (8U << record.log2_sector) - record.zone_spare; }

    /// Gives the disk offset of a bit of a zone.
    [[nodiscard]] s64 disk_at(u32 zone, u32 bit) const noexcept {
        const s64 per_zone = static_cast<s64>(zone_bits()) - (header_gap ? 0 : kZoneHeaderBits);
        return (static_cast<s64>(zone) * per_zone + bit - kZoneHeaderBits - kRecordBits) << record.log2_bpmb;
    }

    /// Gives the disk offset of the map: the start of zone 0 for one zone, else the start of the zone (zones / 2).
    [[nodiscard]] s64 map_at() const noexcept {
        return record.zones == 1 ? 0 : disk_at(record.zones / 2, kZoneHeaderBits);
    }

    /// Reads the map at its place, checks each zone and the cross check, and notes the fragments of each file number.
    [[nodiscard]] Result<void> load_map() {
        const usize sector = usize{1} << record.log2_sector;
        const s64 at = map_at();
        if (at < 0) {
            return fail(ErrorCode::parse, "The ADFS map is before the start of the disk");
        }
        std::vector<u8> map(sector * record.zones);
        if (auto r = read(static_cast<u64>(at), map); !r.ok()) {
            return r;
        }
        u8 cross = 0;
        for (u32 z = 0; z < record.zones; ++z) {
            const u8* zone = map.data() + usize{z} * sector;
            if (zone_sum(zone, sector) != zone[0]) {
                return fail(ErrorCode::parse, "A zone of the ADFS map has a bad check byte");
            }
            cross ^= zone[3];
        }
        if (cross != 0xFF) {
            return fail(ErrorCode::parse, "The zones of the ADFS map do not agree");
        }
        parts.clear();
        // When the spare bits count the zone header, the objects of a zone can reach 32 bits past zone_bits().
        const u32 end =
            header_gap ? std::min<u32>(8U << record.log2_sector, zone_bits() + kZoneHeaderBits) : zone_bits();
        const u32 id_bits = record.id_bits;
        for (u32 z = 0; z < record.zones; ++z) {
            const u8* zone = map.data() + usize{z} * sector;
            /// Gives one bit of the zone.
            const auto bit = [zone](u32 b) { return (zone[b >> 3U] >> (b & 7U)) & 1U; };
            std::set<u32> free;
            u32 link = le16(zone + 1) & 0x7FFFU;
            for (u32 f = link == 0 ? 0 : 8 + link, hops = 0; f != 0 && f < end && hops < end; ++hops) {
                free.insert(f);
                u32 next = 0;
                for (u32 i = 0; i < id_bits && f + i < end; ++i) {
                    next |= bit(f + i) << i;
                }
                f = next == 0 ? 0 : f + next;
            }
            u32 pos = z == 0 ? kZoneHeaderBits + kRecordBits : kZoneHeaderBits;
            while (pos + id_bits < end) {
                u32 id = 0;
                for (u32 i = 0; i < id_bits; ++i) {
                    id |= bit(pos + i) << i;
                }
                u32 stop = pos + id_bits;
                while (stop < end && bit(stop) == 0) {
                    ++stop;
                }
                if (stop >= end) {
                    break;
                }
                if (id >= 2 && !free.contains(pos)) {
                    const s64 off = disk_at(z, pos);
                    if (off >= 0) {
                        parts[id].push_back({z, static_cast<u64>(off), u64{stop - pos + 1} << record.log2_bpmb});
                    }
                }
                pos = stop + 1;
            }
        }
        return {};
    }

    /// Gives the extents of an object of a length at a disc address: one run from a start sector on an old map; the
    /// fragments of the file number from the zone of the number (the middle zone for number 2) on a new map.
    [[nodiscard]] Result<std::vector<Extent>> extents(u32 address, u64 length) const {
        std::vector<Extent> out;
        if (length == 0) {
            return out;
        }
        if (!new_map) {
            if (u64{address} * kSmall + length > bytes) {
                return fail(ErrorCode::parse, "An ADFS object is past the end of the image");
            }
            out.push_back({u64{address} * kSmall, length});
            return out;
        }
        const u32 number = address >> 8U;
        const auto found = parts.find(number);
        if (found == parts.end()) {
            return fail(ErrorCode::parse, "An ADFS object is not in the map");
        }
        const u32 per_zone = std::max<u32>(1, zone_bits() / (record.id_bits + 1));
        const u32 first = number == 2 ? record.zones / 2 : (number / per_zone) % record.zones;
        std::vector<Fragment> order = found->second;
        std::stable_partition(order.begin(), order.end(),
                              /// Puts the fragments of the first zone and after before the others.
                              [first](const Fragment& f) { return f.zone >= first; });
        u64 skip = (address & 0xFFU) == 0 ? 0 : u64{(address & 0xFFU) - 1} << (record.log2_sector + record.log2_share);
        u64 left = length;
        for (const auto& f : order) {
            if (left == 0) {
                break;
            }
            if (skip >= f.length) {
                skip -= f.length;
                continue;
            }
            const u64 n = std::min(f.length - skip, left);
            add_extent(out, f.at + skip, n);
            left -= n;
            skip = 0;
        }
        if (left != 0) {
            return fail(ErrorCode::parse, "An ADFS object is longer than its fragments");
        }
        for (const auto& e : out) {
            if (e.block + e.length > bytes) {
                return fail(ErrorCode::parse, "An ADFS object is past the end of the image");
            }
        }
        return out;
    }

    /// Reads a directory at a disc address and checks its start and end marks.
    [[nodiscard]] Result<std::vector<u8>> directory(u32 address) const {
        auto ext = extents(address, dir_bytes);
        if (!ext.ok()) {
            return ext.error();
        }
        std::vector<u8> out(dir_bytes);
        usize at = 0;
        for (const auto& e : ext.value()) {
            if (auto r = read(e.block, std::span<u8>(out).subspan(at, static_cast<usize>(e.length))); !r.ok()) {
                return r.error();
            }
            at += static_cast<usize>(e.length);
        }
        if (std::equal(out.begin() + 4, out.begin() + 8, "SBPr")) {
            return fail(ErrorCode::unsupported, "RISC OS 4 directories (SBPr) are not read");
        }
        if (!dir_ok(out)) {
            return fail(ErrorCode::parse, "An ADFS directory has no Hugo or Nick mark");
        }
        return out;
    }
};

namespace {

/// Tells if the old map in the first 512 bytes has good check bytes, by either start value of the sum.
bool old_map_ok(const std::array<u8, 512>& m) noexcept {
    const u32 total = le24(&m[0xFC]);
    /// Tells if the check byte of one sector agrees.
    const auto good = [](const u8* sector) {
        return old_map_sum(sector) == sector[0xFF] || old_map_sum(sector, 0) == sector[0xFF];
    };
    return good(m.data()) && good(m.data() + 256) && total >= 16 && m[0x1FE] % 3 == 0 && m[0x1FE] <= 246;
}

/// Finds the map and the root directory of a source, and fills the facts of the volume.
Result<AdfsReader> find_layout(BlockSource& source, AdfsInfo& info) {
    AdfsReader r{source, source.block_count() * source.block_size()};
    if (r.bytes < 0x800) {
        return fail(ErrorCode::parse, "The source is too small for an ADFS disk");
    }
    std::array<u8, 512> fsm{};
    if (auto e = source.read_bytes(0, fsm); !e.ok()) {
        return e.error();
    }
    std::array<u8, 8> mark{};
    /// Tells if "Hugo" or "Nick" is at a byte offset + 1.
    const auto marked = [&](u64 at) {
        if (!source.read_bytes(at, mark).ok()) {
            return false;
        }
        return std::equal(mark.begin() + 1, mark.begin() + 5, "Hugo") ||
               std::equal(mark.begin() + 1, mark.begin() + 5, "Nick");
    };
    if (old_map_ok(fsm) && (marked(0x200) || marked(0x400))) {
        const bool large = !marked(0x200);
        r.dir_bytes = large ? kLargeDir : kSmallDir;
        r.root = large ? 4 : 2;
        const u32 total = le24(&fsm[0xFC]);
        info.sector_bytes = large ? 1024 : 256;
        info.disk_bytes = u64{total} * kSmall;
        info.disk_id = static_cast<u16>(le16(&fsm[0x1FB]));
        info.boot_option = fsm[0x1FD];
        std::array<u8, kNameBytes> name{};
        for (usize a = 0; a < kNameBytes; ++a) {
            name[a] = fsm[0xF7 + a / 2 + ((a & 1U) != 0 ? 255 : 0)];
        }
        info.label = adfs_name(name.data(), kNameBytes, 0x7F);
        info.format = large           ? (total == 3200 ? "D" : "hard disk")
                      : total == 640  ? "S"
                      : total == 1280 ? "M"
                      : total == 2560 ? "L"
                                      : "hard disk";
        return r;
    }
    // A new map: the disc record in zone 0 at the start of the disk, else in the boot block.
    std::vector<DiscRecord> records;
    std::array<u8, 64> rec{};
    if (auto first = DiscRecord::parse(fsm.data() + 4); first && first->zones == 1) {
        records.push_back(*first);
    }
    if (r.bytes >= kBootBlock + 512 && source.read_bytes(kBootBlock + kBootRecord, rec).ok()) {
        if (auto boot = DiscRecord::parse(rec.data())) {
            records.push_back(*boot);
        }
    }
    for (const auto& d : records) {
        for (const bool gap : {true, false}) {
            r.new_map = true;
            r.record = d;
            r.header_gap = gap;
            r.dir_bytes = kLargeDir;
            r.root = d.root;
            if (!r.load_map().ok() || !r.directory(d.root).ok()) {
                continue;
            }
            info.new_map = true;
            info.sector_bytes = 1U << d.log2_sector;
            info.disk_bytes = d.disk_bytes;
            info.zones = d.zones;
            info.id_bits = d.id_bits;
            info.map_bit_bytes = 1U << d.log2_bpmb;
            info.boot_option = d.boot;
            info.disk_id = d.disk_id;
            info.label = d.name;
            info.format = d.disk_bytes == 819200 && d.zones == 1 ? "E"
                          : d.disk_bytes == 1638400              ? "F"
                          : d.disk_bytes == 3276800              ? "G"
                                                                 : "hard disk";
            return r;
        }
    }
    return fail(ErrorCode::parse, "The source has no ADFS volume");
}

}  // namespace

/// Fills a volume from the directories of an ADFS disk.
struct AdfsBuilder {
    AdfsVolume& v;         ///< The volume to fill.
    const AdfsReader& r;   ///< The reader of the image.
    std::set<u32> seen{};  ///< The disc addresses of the directories read, against loops.

    /// Adds a record to a folder and gives its Entry::id.
    u64 add(u64 parent, AdfsVolume::Record rec) {
        rec.entry.id = v.records_.size() + 1;
        v.records_.push_back(std::move(rec));
        const u64 id = v.records_.size();
        (parent == 0 ? v.root_kids_ : v.records_[static_cast<usize>(parent - 1)].kids).push_back(id);
        return id;
    }

    /// Reads the entries of a directory and the folders under it.
    Result<void> folder(u32 address, u64 parent, u32 depth) {
        if (depth > kMaxDepth || !seen.insert(address).second) {
            return fail(ErrorCode::parse, "The ADFS folders are too deep or loop");
        }
        auto dir = r.directory(address);
        if (!dir.ok()) {
            return dir.error();
        }
        const auto& d = dir.value();
        const bool small = r.dir_bytes == kSmallDir;
        const usize end = end_of_entries(d.data(), r.dir_bytes);
        for (usize at = 5; at + kEntryBytes <= end; at += kEntryBytes) {
            const u8* e = d.data() + at;
            AdfsVolume::Record rec;
            rec.entry.name = adfs_name(e, kNameBytes, small ? 0x7F : 0xFF);
            auto& f = rec.file;
            f.load = le32(e + 10);
            f.exec = le32(e + 14);
            const u32 length = le32(e + 18);
            f.disc_address = le24(e + 22);
            if (small) {
                static constexpr std::array<u32, 7> kBits{1, 2, 4, 8, 0x40, 16, 32};  // R W L D E r w.
                for (usize i = 0; i < kBits.size(); ++i) {
                    f.access |= (e[i] & 0x80U) != 0 ? kBits[i] : 0;
                }
            } else {
                f.access = e[25] & 0x3FU;
            }
            f.typed = (f.load >> 20U) == 0xFFF;
            if (f.typed) {
                f.file_type = (f.load >> 8U) & 0xFFFU;
                f.centiseconds = (u64{f.load & 0xFFU} << 32U) | f.exec;
                rec.entry.modified = date_of(f.centiseconds);
            }
            rec.entry.folder = (f.access & 8U) != 0;
            rec.entry.size = rec.entry.folder ? r.dir_bytes : length;
            if (rec.entry.name.empty()) {
                continue;
            }
            if (!rec.entry.folder) {
                auto ext = r.extents(f.disc_address, length);
                if (!ext.ok()) {
                    return ext.error();
                }
                rec.entry.extents = std::move(ext.value());
            }
            const u64 id = add(parent, std::move(rec));
            if (v.records_[static_cast<usize>(id - 1)].entry.folder) {
                if (auto sub = folder(f.disc_address, id, depth + 1); !sub.ok()) {
                    return sub;
                }
            }
        }
        return {};
    }
};

/// Tells if the source has an ADFS map and root directory.
bool has_adfs(BlockSource& source) {
    AdfsInfo info;
    return find_layout(source, info).ok();
}

/// Finds the layout, then reads the directories.
Result<AdfsVolume> open_adfs(BlockSource& source) {
    AdfsVolume v(source);
    auto layout = find_layout(source, v.info_);
    if (!layout.ok()) {
        return layout.error();
    }
    const auto& reader = layout.value();
    v.info_.dir_bytes = reader.dir_bytes;
    if (v.info_.label.empty()) {
        v.info_.label = "$";
    }
    v.root_.name = v.info_.label;
    v.root_.folder = true;
    v.root_.size = reader.dir_bytes;
    AdfsBuilder builder{v, reader};
    if (auto r = builder.folder(reader.root, 0, 0); !r.ok()) {
        return r.error();
    }
    return v;
}

/// Gives the contents of a folder.
const std::vector<u64>& AdfsVolume::kids_of(u64 id) const noexcept {
    return id == 0 ? root_kids_ : records_[static_cast<usize>(id - 1)].kids;
}

/// Gives the entries of the contents of a folder.
Result<std::vector<Entry>> AdfsVolume::list(const Entry& folder) const {
    if (!folder.folder || folder.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a folder of this volume");
    }
    std::vector<Entry> out;
    for (const u64 k : kids_of(folder.id)) {
        out.push_back(records_[static_cast<usize>(k - 1)].entry);
    }
    return out;
}

/// Walks the path one name at a time from the root.
Result<Entry> AdfsVolume::find(std::string_view path) const {
    const Entry* at = &root_;
    while (!path.empty()) {
        while (!path.empty() && path.front() == '/') {
            path.remove_prefix(1);
        }
        if (path.empty()) {
            break;
        }
        const auto slash = path.find('/');
        const auto name = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash);
        if (!at->folder) {
            return fail(ErrorCode::not_found, "Not a folder: " + at->name);
        }
        const Entry* next = nullptr;
        for (const u64 k : kids_of(at->id)) {
            if (same_name(records_[static_cast<usize>(k - 1)].entry.name, name)) {
                next = &records_[static_cast<usize>(k - 1)].entry;
                break;
            }
        }
        if (next == nullptr) {
            return fail(ErrorCode::not_found, "No such file: " + std::string(name));
        }
        at = next;
    }
    return *at;
}

/// Copies the bytes of the extents.
Result<usize> AdfsVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, "The entry is a folder");
    }
    if (offset >= file.size) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    u64 done = 0;
    u64 pos = 0;
    for (const auto& e : file.extents) {
        if (done == want) {
            break;
        }
        if (offset + done < pos + e.length) {
            const u64 inside = offset + done - pos;
            const u64 n = std::min(e.length - inside, want - done);
            if (auto r =
                    source_->read_bytes(e.block + inside, out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !r.ok()) {
                return r.error();
            }
            done += n;
        }
        pos += e.length;
    }
    return static_cast<usize>(done);
}

/// Gives the facts of the record of the entry.
Result<AdfsFile> AdfsVolume::file_info(const Entry& entry) const {
    if (entry.id == 0 || entry.id > records_.size()) {
        return fail(ErrorCode::invalid_argument, "The entry is not a file of this volume");
    }
    return records_[static_cast<usize>(entry.id - 1)].file;
}

/// Visits the entries of each folder in the order of the directory, depth first.
Result<void> AdfsVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) const {
    /// Visits the contents of one folder. It gives false when visit stopped.
    std::function<bool(u64, const std::string&)> go = [&](u64 id, const std::string& prefix) {
        for (const u64 k : kids_of(id)) {
            const auto& r = records_[static_cast<usize>(k - 1)];
            const std::string path = prefix + "/" + r.entry.name;
            if (!visit(path, r.entry)) {
                return false;
            }
            if (r.entry.folder && !go(r.entry.id, path)) {
                return false;
            }
        }
        return true;
    };
    go(0, "");
    return {};
}

namespace {

/// One folder or file of a new image.
struct Node {
    std::string name;          ///< The name as stored ("." given as "/").
    const AdfsNewFile* src{};  ///< The file, or null for the root.
    std::vector<usize> kids;   ///< The contents of a folder, by index.
    u32 address{0};            ///< The start sector (old map) or the disc address (new map).
    u32 parent{0};             ///< The address of the parent folder.
};

/// Tells if a name can be stored: 1 to 10 printable characters without the characters that ADFS keeps for paths.
bool name_ok(std::string_view name) noexcept {
    return !name.empty() && name.size() <= kNameBytes && std::all_of(name.begin(), name.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u > 0x20 && u < 0x7F && std::string_view{"$&*:@^|\\\"# /"}.find(c) == std::string_view::npos;
    });
}

/// Writes a name of up to 10 bytes, ended by 0Dh when it is shorter.
void put_name(u8* p, std::string_view name) {
    for (usize i = 0; i < kNameBytes; ++i) {
        p[i] = i < name.size() ? static_cast<u8>(name[i]) : (i == name.size() ? u8{0x0D} : u8{0});
    }
}

/// Writes a title of up to 19 bytes, ended by 0Dh when it is shorter.
void put_title(u8* p, std::string_view title) {
    for (usize i = 0; i < 19; ++i) {
        p[i] = i < title.size() ? static_cast<u8>(title[i]) : (i == title.size() ? u8{0x0D} : u8{0});
    }
}

/// Writes the directory of a node into the image at a byte offset.
void write_dir(std::vector<u8>& img, u64 at, u32 dir_bytes, bool nick, const std::vector<Node>& nodes, usize index) {
    u8* d = img.data() + static_cast<usize>(at);
    const auto& n = nodes[index];
    const char* mark = nick ? "Nick" : "Hugo";
    d[0] = 0;
    std::copy_n(mark, 4, d + 1);
    std::vector<usize> kids = n.kids;
    std::sort(kids.begin(), kids.end(), [&](usize a, usize b) {
        /// Compares two names without case.
        const auto& x = nodes[a].name;
        const auto& y = nodes[b].name;
        return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end(), [](char p, char q) {
            return std::toupper(static_cast<unsigned char>(p)) < std::toupper(static_cast<unsigned char>(q));
        });
    });
    const bool small = dir_bytes == kSmallDir;
    usize e = 5;
    for (const usize k : kids) {
        const auto& c = nodes[k];
        u8* p = d + e;
        put_name(p, c.name);
        const bool folder = c.src->folder;
        const u64 cs = c.src->centiseconds;
        const u32 type = folder ? 0xFFDU : (c.src->file_type & 0xFFFU);
        put_le(p + 10, 0xFFF00000U | (type << 8U) | ((cs >> 32U) & 0xFFU), 4);
        put_le(p + 14, cs & 0xFFFFFFFFU, 4);
        put_le(p + 18, folder ? dir_bytes : c.src->data.size(), 4);
        put_le(p + 22, c.address, 3);
        if (small) {
            p[0] |= 0x80;  // R.
            if (folder) {
                p[3] |= 0x80;  // D.
            } else {
                p[1] |= 0x80;  // W.
            }
            p[25] = 0;
        } else {
            p[25] = folder ? 0x09 : 0x03;  // DR or WR.
        }
        e += kEntryBytes;
    }
    d[e] = 0;
    const std::string_view name = index == 0 ? "$" : std::string_view{n.name};
    if (small) {
        d[0x4CB] = 0;
        put_name(d + 0x4CC, name);
        put_le(d + 0x4D6, n.parent, 3);
        put_title(d + 0x4D9, name);
    } else {
        d[0x7D7] = 0;
        put_le(d + 0x7DA, n.parent, 3);
        put_title(d + 0x7DD, name);
        put_name(d + 0x7F0, name);
    }
    d[dir_bytes - 6] = 0;
    std::copy_n(mark, 4, d + dir_bytes - 5);
    d[dir_bytes - 1] = dir_sum(d, dir_bytes, end_of_entries(d, dir_bytes));
}

/// Builds the tree of the nodes from the paths of the files.
Result<std::vector<Node>> build_tree(std::span<const AdfsNewFile> files, usize max_entries) {
    std::vector<Node> nodes(1);
    for (const auto& f : files) {
        std::string_view path = f.path;
        while (!path.empty() && path.front() == '/') {
            path.remove_prefix(1);
        }
        usize at = 0;
        for (;;) {
            const auto slash = path.find('/');
            std::string name{path.substr(0, slash)};
            if (!name_ok(name)) {
                return fail(ErrorCode::invalid_argument, "Not an ADFS name: " + f.path);
            }
            std::replace(name.begin(), name.end(), '.', '/');
            const auto& kids = nodes[at].kids;
            const auto found = std::find_if(kids.begin(), kids.end(),
                                            /// Finds a node of the same name.
                                            [&](usize k) { return same_name(nodes[k].name, name); });
            if (slash == std::string_view::npos) {
                if (found != kids.end()) {
                    return fail(ErrorCode::invalid_argument, "Two files have the path " + f.path);
                }
                if (kids.size() >= max_entries) {
                    return fail(ErrorCode::invalid_argument, "Too many entries in the folder of " + f.path);
                }
                nodes.push_back({name, &f, {}, 0, 0});
                nodes[at].kids.push_back(nodes.size() - 1);
                break;
            }
            if (found == kids.end() || !nodes[*found].src->folder) {
                return fail(ErrorCode::invalid_argument, "The folder of " + f.path + " comes later or is a file");
            }
            at = *found;
            path = path.substr(slash + 1);
        }
    }
    return nodes;
}

/// Makes an old map image (S, M, L or D).
Result<std::vector<u8>> make_old_map(AdfsFormat format, std::string_view label, std::span<const AdfsNewFile> files) {
    const bool large = format == AdfsFormat::d;
    const u32 total = format == AdfsFormat::s   ? 640
                      : format == AdfsFormat::m ? 1280
                      : format == AdfsFormat::l ? 2560
                                                : 3200;
    const u32 dir_bytes = large ? kLargeDir : kSmallDir;
    const u32 dir_sectors = dir_bytes / kSmall;
    auto tree = build_tree(files, large ? 77 : 47);
    if (!tree.ok()) {
        return tree.error();
    }
    auto& nodes = tree.value();
    u32 next = large ? 4 : 2;
    nodes[0].address = next;
    next += dir_sectors;
    for (usize i = 1; i < nodes.size(); ++i) {
        nodes[i].address = next;
        next +=
            nodes[i].src->folder ? dir_sectors : static_cast<u32>((nodes[i].src->data.size() + kSmall - 1) / kSmall);
        if (next > total) {
            return fail(ErrorCode::invalid_argument, "The files do not fit on the ADFS disk");
        }
    }
    std::vector<u8> img(static_cast<usize>(u64{total} * kSmall), 0);
    for (usize i = 0; i < nodes.size(); ++i) {
        for (const usize k : nodes[i].kids) {
            nodes[k].parent = nodes[i].address;
        }
    }
    nodes[0].parent = nodes[0].address;
    for (usize i = 0; i < nodes.size(); ++i) {
        if (i == 0 || nodes[i].src->folder) {
            write_dir(img, u64{nodes[i].address} * kSmall, dir_bytes, false, nodes, i);
        } else {
            std::copy(nodes[i].src->data.begin(), nodes[i].src->data.end(),
                      img.begin() + static_cast<std::ptrdiff_t>(u64{nodes[i].address} * kSmall));
        }
    }
    u8* fsm = img.data();
    if (next < total) {
        put_le(fsm, next, 3);
        put_le(fsm + 256, total - next, 3);
        fsm[0x1FE] = 3;
    }
    for (usize a = 0; a < kNameBytes; ++a) {
        fsm[0xF7 + a / 2 + ((a & 1U) != 0 ? 255 : 0)] = a < label.size() ? static_cast<u8>(label[a]) : u8{' '};
    }
    put_le(fsm + 0xFC, total, 3);
    u32 hash = 0x4ADF;
    for (const char c : label) {
        hash = hash * 31 + static_cast<unsigned char>(c);
    }
    put_le(fsm + 0x1FB, hash & 0xFFFFU, 2);
    fsm[0xFF] = old_map_sum(fsm);
    fsm[0x1FF] = old_map_sum(fsm + 256);
    return img;
}

/// Makes an E format image: a new map of one zone (1024-byte sectors, 15-bit IDs, 128 bytes for each map bit).
Result<std::vector<u8>> make_e(std::string_view label, std::span<const AdfsNewFile> files) {
    constexpr u32 kSector = 1024;
    constexpr u32 kIdBits = 15;
    constexpr u32 kLog2Bpmb = 7;
    constexpr u64 kDisk = 819200;
    constexpr u32 kDiskBits = kDisk >> kLog2Bpmb;
    constexpr u32 kFirst = kZoneHeaderBits + kRecordBits;  // The bit of disk byte 0.
    constexpr u32 kZoneEnd = kSector * 8;
    auto tree = build_tree(files, 77);
    if (!tree.ok()) {
        return tree.error();
    }
    auto& nodes = tree.value();
    std::vector<u8> img(kDisk, 0);
    u8* zone = img.data();
    /// Writes an object at a bit of the zone: the ID, zeros and the end bit.
    const auto object = [zone](u32 at, u32 id, u32 bits) {
        for (u32 i = 0; i < kIdBits; ++i) {
            zone[(at + i) >> 3U] |= static_cast<u8>(((id >> i) & 1U) << ((at + i) & 7U));
        }
        const u32 end = at + bits - 1;
        zone[end >> 3U] |= static_cast<u8>(1U << (end & 7U));
    };
    // Number 2: the map (two copies) and the root directory.
    struct Placed {
        u32 at;    ///< The first bit.
        u32 id;    ///< The file number.
        u32 bits;  ///< The bits.
    };
    std::vector<Placed> placed{{kFirst, 2, (2 * kSector + kLargeDir) >> kLog2Bpmb}};
    nodes[0].address = 0x203;
    u32 pos = kFirst + placed[0].bits;
    for (usize i = 1; i < nodes.size(); ++i) {
        const u64 size = nodes[i].src->folder ? kLargeDir : nodes[i].src->data.size();
        const u32 bits = std::max<u32>(kIdBits + 1, static_cast<u32>((size + (1U << kLog2Bpmb) - 1) >> kLog2Bpmb));
        const u32 id = static_cast<u32>(i) + 2;
        if (pos + bits > kFirst + kDiskBits) {
            return fail(ErrorCode::invalid_argument, "The files do not fit on the ADFS disk");
        }
        placed.push_back({pos, id, bits});
        nodes[i].address = id << 8U;
        pos += bits;
    }
    const u32 rest = kFirst + kDiskBits - pos;
    u32 free_at = 0;
    if (rest > kIdBits) {
        free_at = pos;
    } else {
        placed.back().bits += rest;  // Too short for a free space: the last object takes it.
    }
    for (const auto& p : placed) {
        object(p.at, p.id, p.bits);
    }
    if (free_at != 0) {
        object(free_at, 0, rest);
    }
    object(kFirst + kDiskBits, 1, kZoneEnd - kFirst - kDiskBits);  // The bits past the end of the disk: a defect.
    put_le(zone + 1, free_at == 0 ? 0x8000U : ((free_at - 8) | 0x8000U), 2);
    zone[3] = 0xFF;
    u8* rec = zone + 4;
    rec[0] = 10;
    rec[1] = 5;
    rec[2] = 2;
    rec[3] = 2;
    rec[4] = kIdBits;
    rec[5] = kLog2Bpmb;
    rec[6] = 1;
    rec[9] = 1;
    put_le(rec + 12, 0x203, 4);
    put_le(rec + 16, kDisk, 4);
    u32 hash = 0x4ADF;
    for (const char c : label) {
        hash = hash * 31 + static_cast<unsigned char>(c);
    }
    put_le(rec + 20, hash & 0xFFFFU, 2);
    for (usize i = 0; i < kNameBytes; ++i) {
        rec[22 + i] = i < label.size() ? static_cast<u8>(label[i]) : u8{' '};
    }
    zone[0] = zone_sum(zone, kSector);
    std::copy_n(zone, kSector, img.begin() + kSector);
    // The objects start at disk byte (bit - kFirst) << kLog2Bpmb.
    for (usize i = 0; i < nodes.size(); ++i) {
        for (const usize k : nodes[i].kids) {
            nodes[k].parent = nodes[i].address;
        }
    }
    nodes[0].parent = nodes[0].address;
    for (usize i = 0; i < nodes.size(); ++i) {
        const u64 at = i == 0 ? 2 * kSector : u64{placed[i].at - kFirst} << kLog2Bpmb;
        if (i == 0 || nodes[i].src->folder) {
            write_dir(img, at, kLargeDir, true, nodes, i);
        } else {
            std::copy(nodes[i].src->data.begin(), nodes[i].src->data.end(),
                      img.begin() + static_cast<std::ptrdiff_t>(at));
        }
    }
    return img;
}

}  // namespace

/// Makes the image by the map of its format.
Result<std::vector<u8>> make_adfs_image(AdfsFormat format, std::string_view label, std::span<const AdfsNewFile> files) {
    if (label.size() > kNameBytes) {
        return fail(ErrorCode::invalid_argument, "An ADFS disk name has at most 10 characters");
    }
    return format == AdfsFormat::e ? make_e(label, files) : make_old_map(format, label, files);
}

}  // namespace dc::fs

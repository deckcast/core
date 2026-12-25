// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/scrambled_image.hpp>

#include "raw_scan.hpp"
#include "toc_layout.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

namespace dc::fs {

using namespace detail;

namespace {

/// The sectors that the write offset of a disc can move the data by, with a margin.
constexpr s64 kMaxOffsetSectors = 16;
/// The sectors at the start of a data track that the search for a header examines.
constexpr s64 kSearchSectors = 1024;
/// The sectors from a lead-out to the first track of the next session, with a margin. A dump can leave them out.
constexpr s64 kSessionGapSectors = 11400 + kMaxOffsetSectors;
/// The sectors of sub-channel that one read holds.
constexpr u32 kSubChunkSectors = 4096;
/// The largest TOC file that is read. A full TOC has fewer than 200 entries.
constexpr u64 kMaxTocBytes = 65536;

/// Where the sectors of a session are in the file.
struct Placement {
    s64 origin{0};                       ///< The byte offset of LBA 0. It can be before the start of the file.
    SectorForm form{SectorForm::plain};  ///< The form of the data sectors.
};

/// The sub-channel file of a dump. Record n is the sector n - origin.
struct SubFile {
    std::filesystem::path path;           ///< The file.
    s64 origin{0};                        ///< The record of LBA 0.
    s64 count{0};                         ///< The records.
    SubFormat format{SubFormat::packed};  ///< The format of the records.
};

/// Gives the companion of a file with the first extension that exists, in lower case or in upper case.
std::optional<std::filesystem::path> companion_of(const std::filesystem::path& file,
                                                  std::initializer_list<const char*> extensions) {
    for (const char* ext : extensions) {
        auto other = file;
        if (std::filesystem::exists(other.replace_extension(ext))) {
            return other;
        }
    }
    return std::nullopt;
}

/// Reads a small companion file. It gives no bytes for a file that is missing or too large.
std::vector<u8> small_file(const std::optional<std::filesystem::path>& file) {
    if (!file) {
        return {};
    }
    std::ifstream in(*file, std::ios::binary);
    std::vector<u8> bytes(kMaxTocBytes + 1);
    bytes.resize(read_at(in, 0, bytes));
    return bytes.size() > kMaxTocBytes ? std::vector<u8>{} : bytes;
}

/// Gives the layout of the first TOC companion that is usable, or nothing.
std::optional<DiscLayout> layout_from_companions(const std::filesystem::path& file) {
    const auto usable = [](const std::vector<TocEntry>& entries) -> std::optional<DiscLayout> {
        auto layout = layout_of_toc(entries);
        if (!finish_tracks(layout).ok() || !layout.valid()) {
            return std::nullopt;
        }
        return layout;
    };
    if (auto layout = usable(full_toc_entries(small_file(companion_of(file, {".fulltoc", ".FULLTOC"}))))) {
        return layout;
    }
    if (const auto ccd = companion_of(file, {".ccd", ".CCD"})) {
        if (auto read = read_ccd_layout(*ccd); read.ok()) {
            return std::move(read.value().layout);
        }
    }
    return usable(toc_entries(small_file(companion_of(file, {".toc", ".TOC"}))));
}

/// Finds the first data sector from a byte offset to another whose LBA is in [first, end) and whose next sector has the
/// next LBA. It searches both forms, and gives the placement that the header tells.
std::optional<Placement> find_placement(std::ifstream& in, s64 from, s64 to, s64 first, s64 end) {
    constexpr u32 kChunk = u32{1} << 20U;
    constexpr usize kHeaderBytes = 16;
    // A chunk holds one more sector and its header, so that the next header is always in the buffer.
    std::vector<u8> buffer(kChunk + kRawSectorBytes + kHeaderBytes);
    for (s64 at = std::max<s64>(from, 0); at < to; at += s64{kChunk}) {
        const usize got = read_at(in, static_cast<u64>(at), buffer);
        const auto bytes = std::span<const u8>(buffer.data(), got);
        std::optional<std::pair<usize, Placement>> best;
        for (const auto form : {SectorForm::scrambled, SectorForm::plain}) {
            usize pos = 0;
            while (const auto found = find_sector(bytes.subspan(pos), form)) {
                pos += *found;
                if (pos >= kChunk || pos + kRawSectorBytes + kHeaderBytes > got) {
                    break;
                }
                u8 mode = 0;
                const s64 lba = header_of(bytes.data() + pos, mode, form);
                if (lba >= first && lba < end &&
                    header_of(bytes.data() + pos + kRawSectorBytes, mode, form) == lba + 1) {
                    if (!best || pos < best->first) {
                        best = {pos, {at + static_cast<s64>(pos) - lba * s64{kRawSectorBytes}, form}};
                    }
                    break;
                }
                ++pos;
            }
        }
        if (best) {
            return best->second;
        }
        if (got < buffer.size()) {
            break;
        }
    }
    return std::nullopt;
}

/// Gives the byte offset of LBA 0 for a write offset of 0: after the lead-in for a redumper file that is long enough to
/// have one, else the start of the file.
s64 nominal_origin(const std::filesystem::path& file, u64 size) {
    constexpr u64 kLeadInBytes = u64{kScramLeadInSectors} * kRawSectorBytes;
    const bool lead_in = text::ascii_lower(path_to_utf8(file.extension())) != ".scm" && size > kLeadInBytes;
    return lead_in ? static_cast<s64>(kLeadInBytes) : 0;
}

/// Finds the placement of each session from the headers of its first data track that has one. A session without a data
/// sector has the placement of the session before it, and a first session the placement of the next. It fails with
/// parse when the layout has a data track and no session has a data sector.
Result<std::vector<Placement>> find_placements(std::ifstream& in, const DiscLayout& layout, s64 nominal) {
    constexpr s64 kLeadInBytes = s64{kScramLeadInSectors} * kRawSectorBytes;
    std::vector<std::optional<Placement>> found(layout.sessions.size());
    bool has_data = false;
    s64 origin = nominal;
    for (usize s = 0; s < layout.sessions.size(); ++s) {
        for (const auto& t : layout.tracks) {
            if (t.session != layout.sessions[s].number || t.mode == TrackMode::audio || found[s]) {
                continue;
            }
            has_data = true;
            // A dump without the gaps between the sessions has the sectors of a later session at an earlier place.
            const s64 before = kMaxOffsetSectors + static_cast<s64>(s) * kSessionGapSectors;
            const auto search = [&](s64 base) {
                return find_placement(in, base + (t.start - before) * s64{kRawSectorBytes},
                                      base + (t.start + kSearchSectors) * s64{kRawSectorBytes}, t.start, t.end);
            };
            found[s] = search(origin);
            if (!found[s] && origin == nominal) {
                found[s] = search(nominal == 0 ? kLeadInBytes : 0);  // The other place for the start of the disc.
            }
            if (found[s]) {
                origin = found[s]->origin;
            }
        }
    }
    const auto first = std::find_if(found.begin(), found.end(), [](const auto& p) { return p.has_value(); });
    if (first == found.end() && has_data) {
        return fail(ErrorCode::parse, "no sector of the data tracks is in the file");
    }
    std::vector<Placement> placements;
    Placement current = first == found.end() ? Placement{nominal, SectorForm::plain} : **first;
    for (const auto& p : found) {
        current = p.value_or(current);
        placements.push_back(current);
    }
    return placements;
}

/// Finds the sub-channel companion of a dump and the record of LBA 0, from two records in sequence with the times of
/// the program area. It gives nothing without a usable file.
std::optional<SubFile> find_sub_file(const std::filesystem::path& file) {
    const auto path = companion_of(file, {".subcode", ".SUBCODE", ".sub", ".SUB"});
    if (!path) {
        return std::nullopt;
    }
    std::ifstream in(*path, std::ios::binary);
    std::vector<u8> buffer(usize{kSubChunkSectors} * kSubchannelBytes);
    SubFile sub;
    sub.path = *path;
    std::array<s64, 2> last{-2, -2};  // The origin that the record before gave, for each format.
    for (u64 record = 0;;) {
        const usize records = read_at(in, record * kSubchannelBytes, buffer) / kSubchannelBytes;
        for (usize i = 0; i < records; ++i, ++record) {
            for (const auto format : {SubFormat::packed, SubFormat::raw}) {
                const auto q = parse_q(buffer.data() + i * kSubchannelBytes, format);
                if (q.lba == kNoHeader) {
                    continue;
                }
                const s64 origin = static_cast<s64>(record) - q.lba;
                auto& before = last[static_cast<usize>(format)];
                if (origin == before) {
                    auto size = size_of(*path);
                    if (!size.ok()) {
                        return std::nullopt;
                    }
                    sub.origin = origin;
                    sub.format = format;
                    sub.count = static_cast<s64>(size.value() / kSubchannelBytes);
                    return sub;
                }
                before = origin;
            }
        }
        if (records < kSubChunkSectors) {
            return std::nullopt;
        }
    }
}

/// Reads the Q channels of the sectors from LBA 0 to end. A sector that the file does not hold gets an empty entry.
std::vector<QEntry> read_q(const SubFile& sub, s32 end) {
    std::vector<QEntry> q(static_cast<usize>(std::max(end, 0)));
    std::ifstream in(sub.path, std::ios::binary);
    std::vector<u8> buffer(usize{kSubChunkSectors} * kSubchannelBytes);
    s64 lba = std::max<s64>(0, -sub.origin);
    while (lba < end) {
        const usize got = read_at(in, static_cast<u64>(sub.origin + lba) * kSubchannelBytes, buffer);
        const usize records = std::min(got / kSubchannelBytes, static_cast<usize>(end - lba));
        for (usize i = 0; i < records; ++i) {
            q[static_cast<usize>(lba) + i] = parse_q(buffer.data() + i * kSubchannelBytes, sub.format);
        }
        lba += static_cast<s64>(records);
        if (records == 0) {
            break;
        }
    }
    return q;
}

/// Sets the pregaps and the later indexes of a layout from the Q channels. A Q channel whose time is not the LBA of its
/// record is not used. The layout does not change when the result is not valid.
void apply_q(DiscLayout& layout, std::span<const QEntry> q) {
    DiscLayout changed = layout;
    for (usize i = 0; i < changed.tracks.size(); ++i) {
        auto& t = changed.tracks[i];
        const bool session_start = i == 0 || changed.tracks[i - 1].session != t.session;
        if (i > 0 && session_start) {
            continue;  // finish_tracks() gives the pregap of a later session.
        }
        // The pregap is before the start: go back to the last sector of the track before.
        const s32 first = session_start ? 0 : changed.tracks[i - 1].start + 1;
        for (s32 lba = std::min(t.start, static_cast<s32>(q.size())) - 1; lba >= first; --lba) {
            const auto& e = q[static_cast<usize>(lba)];
            if (e.lba != lba) {
                continue;
            }
            if (e.track != t.number || e.index != 0) {
                break;
            }
            t.pregap = lba;
        }
    }
    for (auto& t : changed.tracks) {
        if (!t.indexes.empty()) {
            continue;  // The CCD file has the indexes.
        }
        for (s32 lba = t.start + 1; lba < std::min(t.end, static_cast<s32>(q.size())); ++lba) {
            const auto& e = q[static_cast<usize>(lba)];
            if (e.lba == lba && e.track == t.number && e.index == t.indexes.size() + 2) {
                t.indexes.push_back(lba);
            }
        }
    }
    if (finish_tracks(changed).ok() && changed.valid()) {
        layout = std::move(changed);
    }
}

/// Sets the mode of each data track from the header of its first sector that has one.
void set_modes(std::ifstream& in, DiscLayout& layout, const std::vector<Placement>& placements) {
    constexpr s32 kSectors = 16;
    for (auto& t : layout.tracks) {
        if (t.mode == TrackMode::audio) {
            continue;
        }
        const auto& p = placements[*layout.session_index(t.session)];
        for (s32 lba = t.start; lba < std::min(t.end, t.start + kSectors); ++lba) {
            const s64 at = p.origin + lba * s64{kRawSectorBytes};
            std::array<u8, 16> head{};
            u8 mode = 0;
            if (at >= 0 && read_at(in, static_cast<u64>(at), head) == head.size() &&
                header_of(head.data(), mode, p.form) == lba) {
                t.mode = mode == 2 ? TrackMode::mode2 : TrackMode::mode1;
                break;
            }
        }
    }
}

/// Makes one extent for each track, from its pregap to its end, without the sectors that are not in the file.
std::vector<ImageExtent> place_tracks(const DiscLayout& layout, const std::vector<Placement>& placements, u64 size) {
    std::vector<ImageExtent> extents;
    for (const auto& t : layout.tracks) {
        const auto& p = placements[*layout.session_index(t.session)];
        s64 first = std::max<s64>(t.pregap, 0);
        if (p.origin < 0) {
            first = std::max(first, (-p.origin + kRawSectorBytes - 1) / kRawSectorBytes);
        }
        const s64 stored = std::max<s64>(static_cast<s64>(size) - p.origin, 0) / kRawSectorBytes;
        const s64 end = std::min<s64>(t.end, stored);
        if (first >= end) {
            continue;
        }
        ImageExtent e;
        e.first = static_cast<s32>(first);
        e.count = static_cast<u32>(end - first);
        e.offset = static_cast<u64>(p.origin + first * kRawSectorBytes);
        e.mode = t.mode;
        e.scrambled = t.mode != TrackMode::audio && p.form == SectorForm::scrambled;
        extents.push_back(e);
    }
    return extents;
}

/// Gives the layout of a dump without a TOC: from the Q channels, else from the headers of the sectors.
Result<Built> layout_from_sectors(std::ifstream& in, u64 size, s64 nominal, const std::optional<SubFile>& sub) {
    constexpr s64 kMaxLba = 0x7FFFFFFF;
    auto placement =
        find_placement(in, nominal - kMaxOffsetSectors * s64{kRawSectorBytes}, static_cast<s64>(size), 0, kMaxLba);
    const Placement p = placement.value_or(Placement{nominal, SectorForm::plain});
    // The scan starts at LBA 0, or at the first whole sector after it.
    const s64 first = p.origin < 0 ? (-p.origin + kRawSectorBytes - 1) / kRawSectorBytes : 0;
    auto scan = scan_sectors(in, size, static_cast<u64>(p.origin + first * kRawSectorBytes), kRawSectorBytes,
                             std::nullopt, p.form);
    if (!scan.ok()) {
        return scan.error();
    }
    auto& sc = scan.value();
    if (sub) {
        auto q = read_q(*sub, static_cast<s32>(std::min<s64>(first + sc.count, kMaxLba)));
        q.erase(q.begin(), q.begin() + static_cast<std::ptrdiff_t>(std::min<s64>(first, std::ssize(q))));
        // The first lead-out ends the disc.
        const auto lead_out =
            std::find_if(q.begin(), q.end(), [](const QEntry& e) { return e.track == kLeadOutTrack; });
        const auto count = static_cast<u32>(lead_out - q.begin());
        if (count > 0) {
            sc.q = std::move(q);
            sc.count = count;
            if (auto built = layout_from_q(sc)) {
                built->extents = place_tracks(built->layout, {p}, size);
                return std::move(*built);
            }
            sc.count = static_cast<u32>(sc.lbas.size());
        }
    }
    // With a data track at the start, a short run of other sectors at the end is the lead-out.
    auto built = layout_from_runs(sc, !sc.modes.empty() && sc.modes.front() != 0);
    if (!built) {
        return fail(ErrorCode::parse, "no usable track layout");
    }
    built->layout.estimated = true;
    return std::move(*built);
}

/// Gives each extent the sub-channel file, when the file holds the sub-channel of all the extents.
void add_sub_file(std::vector<ImageExtent>& extents, const SubFile& sub) {
    const bool complete = std::all_of(extents.begin(), extents.end(), [&](const ImageExtent& e) {
        return sub.origin + e.first >= 0 && sub.origin + e.first + s64{e.count} <= sub.count;
    });
    if (!complete) {
        return;
    }
    for (auto& e : extents) {
        e.sub_file = 1;
        e.sub_offset = static_cast<u64>(sub.origin + e.first) * kSubchannelBytes;
        e.sub_format = sub.format;
    }
}

}  // namespace

/// The TOC companions, the write offset of each session, then the sub-channel; without a TOC, a scan of the file.
Result<std::unique_ptr<DiscImage>> open_scrambled_image(const std::filesystem::path& file) {
    auto size = size_of(file);
    if (!size.ok()) {
        return size.error();
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    const auto failed = [&](const Error& e) { return fail(e.code, path_to_utf8(file) + ": " + e.message); };
    const s64 nominal = nominal_origin(file, size.value());
    const auto sub = find_sub_file(file);
    Built built;
    if (auto layout = layout_from_companions(file)) {
        built.layout = std::move(*layout);
        // The sectors before index 1 of track 1 are its pregap, also when they hold audio.
        built.layout.tracks.front().pregap = std::min(built.layout.tracks.front().pregap, 0);
        auto placements = find_placements(in, built.layout, nominal);
        if (!placements.ok()) {
            return failed(placements.error());
        }
        if (sub) {
            apply_q(built.layout, read_q(*sub, built.layout.end()));
        }
        set_modes(in, built.layout, placements.value());
        built.extents = place_tracks(built.layout, placements.value(), size.value());
        if (built.extents.empty()) {
            return fail(ErrorCode::parse, path_to_utf8(file) + " has no sector of its tracks");
        }
    } else {
        auto scanned = layout_from_sectors(in, size.value(), nominal, sub);
        if (!scanned.ok()) {
            return failed(scanned.error());
        }
        built = std::move(scanned.value());
    }
    std::vector<std::filesystem::path> files{file};
    if (sub) {
        add_sub_file(built.extents, *sub);
        files.push_back(sub->path);
    }
    return std::make_unique<DiscImage>(std::move(built.layout), std::move(files), std::move(built.extents));
}

}  // namespace dc::fs

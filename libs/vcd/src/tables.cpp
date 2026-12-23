// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/byte_order.hpp>
#include <deckcast/vcd/tables.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace dc::vcd {

using endian::append_be;
using endian::be16;
using endian::be32;
using endian::put_be16;
using endian::put_be32;

namespace {

// INFO.
constexpr usize kInfoAlbum = 0x0A;
constexpr usize kAlbumBytes = 16;
constexpr usize kInfoCount = 0x1A;
constexpr usize kInfoNumber = 0x1C;
constexpr usize kInfoPal = 0x1E;
constexpr usize kInfoFlags = 0x2B;
constexpr usize kInfoPsd = 0x2C;
constexpr usize kInfoFirstSegment = 0x30;
constexpr usize kInfoMultiplier = 0x33;
constexpr usize kInfoLists = 0x34;
constexpr usize kInfoSegments = 0x36;
constexpr usize kInfoContents = 0x38;
constexpr u8 kFlagSecondList = 0x20;
constexpr u8 kFlagSecondTrack = 0x40;
constexpr u8 kFlagExtended = 0x80;

// ENTRIES, TRACKS.SVD and SEARCH.DAT.
constexpr usize kEntriesFirst = 12;
constexpr usize kEntryBytes = 4;
constexpr usize kTracksFirst = 11;
constexpr usize kSearchFirst = 13;
constexpr usize kAddressBytes = 3;

// The playback control.
constexpr u32 kMultiplier = 8;
constexpr u16 kDisabled = 0xFFFF;
constexpr u16 kDefaultByEntry = 0xFFFE;
constexpr u16 kDefaultByEntryNoNumber = 0xFFFD;
constexpr u8 kPlayType = 0x10;
constexpr u8 kSelectionType = 0x18;
constexpr u8 kSelectionTypeExtended = 0x1A;
constexpr u8 kEndType = 0x1F;
constexpr usize kPlayHead = 14;
constexpr usize kSelectionHead = 20;
constexpr usize kEndBytes = 8;
constexpr usize kFixedAreas = 4;
constexpr u16 kHiddenList = 0x8000;
constexpr u8 kFinishItem = 0x80;
constexpr u32 kEntryNumbers = 100;
constexpr u32 kSegmentNumbers = 1000;

/// Writes ASCII text at a position.
void put_text(std::span<u8> out, usize at, std::string_view text) noexcept {
    std::copy(text.begin(), text.end(), out.begin() + static_cast<ssize>(at));
}

/// Tells if the bytes start with an ASCII text.
bool starts_with(std::span<const u8> bytes, std::string_view text) noexcept {
    return bytes.size() >= text.size() && std::equal(text.begin(), text.end(), bytes.begin());
}

/// Writes a BCD address.
void put_address(u8* out, const fs::BcdAddress& address) noexcept {
    out[0] = address.minute;
    out[1] = address.second;
    out[2] = address.frame;
}

/// Writes the disc address of a logical sector.
void put_sector(u8* out, u32 sector) noexcept {
    put_address(out, fs::bcd_address(sector + fs::kSectorAddressOffset));
}

/// Reads the disc address of a logical sector. An address before sector 0 gives 0.
u32 get_sector(const u8* in) noexcept {
    const u32 frames = fs::frames_of({in[0], in[1], in[2]});
    return frames > fs::kSectorAddressOffset ? frames - fs::kSectorAddressOffset : 0;
}

/// Gives the number of 75ths of a second of a time.
u32 frames_of_time(s64 ticks) noexcept {
    return static_cast<u32>(std::max<s64>(ticks, 0) * 75 / kTicksPerSecond);
}

}  // namespace

/// Takes the sound from the channel mode (Video CD) or from the number of streams (Super Video CD).
Contents contents_of(const StreamFacts& facts, DiscKind kind) noexcept {
    Contents out{SoundContents::none, facts.picture, facts.system(), false};
    if (facts.audio.empty()) {
        return out;
    }
    if (kind == DiscKind::super_video_cd) {
        out.sound = facts.audio.size() > 1 ? SoundContents::stereo : SoundContents::mono;
        return out;
    }
    switch (facts.audio.front().mode) {
        case AudioMode::mono: out.sound = SoundContents::mono; break;
        case AudioMode::dual_channel: out.sound = SoundContents::dual; break;
        default: out.sound = SoundContents::stereo; break;
    }
    return out;
}

/// Puts the sound into bits 0 and 1, the pictures into bits 2 to 4 and the continuation into bit 5.
u8 to_byte(const Contents& contents) noexcept {
    u32 video = static_cast<u32>(contents.picture);
    if (video != 0 && contents.system == VideoSystem::pal) {
        video += 4;
    }
    return static_cast<u8>(static_cast<u32>(contents.sound) | (video << 2U) | (contents.continued ? 0x20U : 0U));
}

/// Takes the bits apart.
Contents contents_from(u8 byte) noexcept {
    const u32 video = (byte >> 2U) & 7U;
    return {static_cast<SoundContents>(byte & 3U), static_cast<PictureKind>(video & 3U),
            video >= 4 ? VideoSystem::pal : VideoSystem::ntsc, (byte & 0x20U) != 0};
}

/// Writes each field at its place. The rest of the sector is 0.
std::vector<u8> make_info(const InfoTable& info) {
    std::vector<u8> out(kTableBytes, 0);
    const bool vcd = info.kind == DiscKind::video_cd;
    put_text(out, 0, vcd ? "VIDEO_CD" : "SUPERVCD");
    out[8] = vcd ? 2 : 1;
    std::fill_n(out.begin() + kInfoAlbum, kAlbumBytes, u8{' '});
    put_text(out, kInfoAlbum, std::string_view(info.album).substr(0, kAlbumBytes));
    put_be16(&out[kInfoCount], info.disc_count);
    put_be16(&out[kInfoNumber], info.disc_number);
    for (usize i = 0; i < std::min(info.tracks.size(), kMaxTracks); ++i) {
        if (info.tracks[i] == VideoSystem::pal) {
            out[kInfoPal + i / 8] = static_cast<u8>(out[kInfoPal + i / 8] | (1U << (i % 8)));
        }
    }
    out[kInfoFlags] =
        static_cast<u8>(((info.restriction & 3U) << 1U) | (info.next_disc_second_list ? kFlagSecondList : 0U) |
                        (info.next_disc_second_track ? kFlagSecondTrack : 0U) | (info.extended ? kFlagExtended : 0U));
    put_be32(&out[kInfoPsd], info.psd_bytes);
    // Without playback control, the address of the segments and the multiplier stay 0.
    if (info.psd_bytes > 0) {
        put_sector(&out[kInfoFirstSegment], info.first_segment);
        out[kInfoMultiplier] = kMultiplier;
    }
    put_be16(&out[kInfoLists], info.highest_list);
    const usize segments = std::min(info.segments.size(), kMaxSegments);
    put_be16(&out[kInfoSegments], static_cast<u32>(segments));
    for (usize i = 0; i < segments; ++i) {
        out[kInfoContents + i] = to_byte(info.segments[i]);
    }
    return out;
}

/// Checks the ID and reads each field.
Result<InfoTable> read_info(std::span<const u8> bytes) {
    const bool vcd = starts_with(bytes, "VIDEO_CD");
    if (bytes.size() < kTableBytes || (!vcd && !starts_with(bytes, "SUPERVCD"))) {
        return fail(ErrorCode::parse, "The disc has no Video CD information (INFO)");
    }
    InfoTable out;
    out.kind = vcd ? DiscKind::video_cd : DiscKind::super_video_cd;
    out.album.assign(reinterpret_cast<const char*>(&bytes[kInfoAlbum]), kAlbumBytes);
    out.album.erase(out.album.find_last_not_of(std::string_view(" \0", 2)) + 1);
    out.disc_count = be16(&bytes[kInfoCount]);
    out.disc_number = be16(&bytes[kInfoNumber]);
    for (usize i = 0; i < kMaxTracks; ++i) {
        const bool pal = ((bytes[kInfoPal + i / 8] >> (i % 8)) & 1U) != 0;
        out.tracks.push_back(pal ? VideoSystem::pal : VideoSystem::ntsc);
    }
    const u8 flags = bytes[kInfoFlags];
    out.restriction = static_cast<u8>((flags >> 1U) & 3U);
    out.next_disc_second_list = (flags & kFlagSecondList) != 0;
    out.next_disc_second_track = (flags & kFlagSecondTrack) != 0;
    out.extended = vcd && (flags & kFlagExtended) != 0;
    out.psd_bytes = be32(&bytes[kInfoPsd]);
    out.first_segment = get_sector(&bytes[kInfoFirstSegment]);
    out.highest_list = be16(&bytes[kInfoLists]);
    const usize segments = std::min<usize>(be16(&bytes[kInfoSegments]), kMaxSegments);
    for (usize i = 0; i < segments; ++i) {
        out.segments.push_back(contents_from(bytes[kInfoContents + i]));
    }
    return out;
}

/// Writes the head and 4 bytes for each entry.
std::vector<u8> make_entries(DiscKind kind, std::span<const EntryPlace> entries) {
    std::vector<u8> out(kTableBytes, 0);
    const usize count = std::min(entries.size(), kMaxEntries);
    put_text(out, 0, "ENTRYVCD");
    out[8] = kind == DiscKind::video_cd ? 2 : 1;
    put_be16(&out[10], static_cast<u32>(count));
    for (usize i = 0; i < count; ++i) {
        u8* p = &out[kEntriesFirst + i * kEntryBytes];
        p[0] = fs::to_bcd(entries[i].track);
        put_sector(p + 1, entries[i].sector);
    }
    return out;
}

/// Checks the ID and the count and reads each entry.
Result<std::vector<EntryPlace>> read_entries(std::span<const u8> bytes) {
    if (bytes.size() < kTableBytes || !starts_with(bytes, "ENTRY")) {
        return fail(ErrorCode::parse, "The disc has no table of entries (ENTRIES)");
    }
    const usize count = be16(&bytes[10]);
    if (count > kMaxEntries) {
        return fail(ErrorCode::parse, "The table of entries has too many entries");
    }
    std::vector<EntryPlace> out;
    for (usize i = 0; i < count; ++i) {
        const u8* p = &bytes[kEntriesFirst + i * kEntryBytes];
        out.push_back({static_cast<u8>(fs::from_bcd(p[0])), get_sector(p + 1)});
    }
    return out;
}

/// Adds the start of the number range of the kind to the index of the item.
u16 ItemNumbers::number_of(const PlayRef& item) const noexcept {
    switch (item.kind) {
        case PlayRef::Kind::track: return item.item < kMaxTracks ? static_cast<u16>(item.item + 2) : u16{0};
        case PlayRef::Kind::entry:
            return item.item < first_entry.size()
                       ? static_cast<u16>(kEntryNumbers + first_entry[item.item] + item.entry)
                       : u16{0};
        case PlayRef::Kind::segment:
            return item.item < first_segment.size() ? static_cast<u16>(kSegmentNumbers + first_segment[item.item])
                                                    : u16{0};
        default: return 0;
    }
}

/// Finds the number range, then the last track or segment item that starts at or before the number.
PlayRef ItemNumbers::item_of(u16 number) const noexcept {
    /// Finds the last start that is not after a value, as an index.
    const auto last_before = [](const std::vector<u32>& starts, u32 value) {
        return static_cast<u32>(std::upper_bound(starts.begin(), starts.end(), value) - starts.begin());
    };
    if (number >= 2 && number <= 99) {
        return {PlayRef::Kind::track, number - 2U, 0};
    }
    if (number >= kEntryNumbers && number < kEntryNumbers + kMaxEntries) {
        const u32 entry = number - kEntryNumbers;
        const u32 track = last_before(first_entry, entry);
        return track == 0 ? PlayRef{} : PlayRef{PlayRef::Kind::entry, track - 1, entry - first_entry[track - 1]};
    }
    if (number >= kSegmentNumbers && number < kSegmentNumbers + kMaxSegments) {
        const u32 item = last_before(first_segment, number - kSegmentNumbers);
        return item == 0 ? PlayRef{} : PlayRef{PlayRef::Kind::segment, item - 1, 0};
    }
    return {};
}

/// Takes the first entry of each track, and each segment that does not continue an item.
ItemNumbers ItemNumbers::from_tables(std::span<const EntryPlace> entries, std::span<const Contents> segments) {
    ItemNumbers out;
    for (usize i = 0; i < entries.size(); ++i) {
        // A track without an entry gets the place of the next track.
        while (entries[i].track >= 2 && out.first_entry.size() + 1 < entries[i].track) {
            out.first_entry.push_back(static_cast<u32>(i));
        }
    }
    for (usize i = 0; i < segments.size(); ++i) {
        if (!segments[i].continued) {
            out.first_segment.push_back(static_cast<u32>(i));
        }
    }
    return out;
}

/// Uses steps of 1 s up to 60 s, then steps of 10 s.
u8 wait_byte(s32 seconds) noexcept {
    if (seconds < 0) {
        return 255;
    }
    return static_cast<u8>(seconds <= 60 ? seconds : std::min(60 + (seconds - 60 + 5) / 10, 254));
}

/// Does the opposite of wait_byte().
s32 wait_seconds(u8 byte) noexcept {
    return byte == 255 ? kNoEnd : byte <= 60 ? byte : 60 + (byte - 60) * 10;
}

namespace {

/// Tells if one of the links of a selection list has an area.
bool has_areas(const ControlList& list, const SelectionList& selection) noexcept {
    return !list.previous.area.empty() || !list.next.area.empty() || !list.back.area.empty() ||
           !selection.by_default.area.empty() ||
           std::any_of(selection.choices.begin(), selection.choices.end(),
                       [](const Link& link) { return !link.area.empty(); });
}

/// Writes the lists. A list can point to a list that comes later, so the size pass comes before the write pass.
class ControlWriter {
public:
    /// Makes the writer.
    ControlWriter(std::span<const ControlList> lists, const ItemNumbers& numbers, ControlForm form)
        : lists_(lists), numbers_(numbers), form_(form) {}

    /// Places and writes all lists.
    Result<ControlTables> run();

private:
    /// Gives the size of a list in bytes.
    [[nodiscard]] usize size_of(const ControlList& list) const noexcept;
    /// Tells if a selection list gets its areas.
    [[nodiscard]] bool writes_areas(const ControlList& list, const SelectionList& selection) const noexcept {
        return form_ == ControlForm::extended || (form_ == ControlForm::super_video && has_areas(list, selection));
    }
    /// Appends the offset of a link.
    void put_link(const Link& link) {
        append_be(psd_, link.list && *link.list < offsets_.size() ? offsets_[*link.list] : kDisabled, 2);
    }
    /// Appends an area.
    void put_area(const Area& area) { psd_.insert(psd_.end(), {area.left, area.top, area.right, area.bottom}); }
    /// Appends the list ID of a list.
    void put_id(usize index) { append_be(psd_, (index + 1) | (lists_[index].hidden ? kHiddenList : 0U), 2); }
    /// Appends the links that all lists have.
    void put_keys(const ControlList& list) {
        put_link(list.previous);
        put_link(list.next);
        put_link(list.back);
    }
    /// Appends a play list.
    void put(usize index, const PlayList& list);
    /// Appends a selection list.
    void put(usize index, const SelectionList& list);
    /// Appends an end list.
    void put(usize index, const EndList& list);

    std::span<const ControlList> lists_;
    const ItemNumbers& numbers_;
    ControlForm form_;
    std::vector<u16> offsets_;
    std::vector<u8> psd_;
};

/// Adds the head, the items or links, and the areas.
usize ControlWriter::size_of(const ControlList& list) const noexcept {
    if (const auto* play = std::get_if<PlayList>(&list.body)) {
        return kPlayHead + 2 * play->items.size();
    }
    if (const auto* selection = std::get_if<SelectionList>(&list.body)) {
        const usize links = selection->choices.size();
        return kSelectionHead + 2 * links + (writes_areas(list, *selection) ? 4 * (kFixedAreas + links) : 0);
    }
    return kEndBytes;
}

/// Writes the head, the times and the item numbers.
void ControlWriter::put(usize index, const PlayList& list) {
    psd_.push_back(kPlayType);
    psd_.push_back(static_cast<u8>(list.items.size()));
    put_id(index);
    put_keys(lists_[index]);
    append_be(psd_, std::min<u32>(list.play_time, 0xFFFF), 2);
    psd_.push_back(wait_byte(list.wait));
    psd_.push_back(wait_byte(list.pause_wait));
    for (const PlayRef& item : list.items) {
        append_be(psd_, numbers_.number_of(item), 2);
    }
}

/// Writes the head, the links and then the areas, if the form has them.
void ControlWriter::put(usize index, const SelectionList& list) {
    using DefaultMode = SelectionList::DefaultMode;
    const bool areas = writes_areas(lists_[index], list);
    psd_.push_back(form_ == ControlForm::extended ? kSelectionTypeExtended : kSelectionType);
    psd_.push_back(form_ == ControlForm::super_video && areas ? 1 : 0);
    psd_.push_back(static_cast<u8>(list.choices.size()));
    psd_.push_back(list.first_number);
    put_id(index);
    put_keys(lists_[index]);
    if (list.default_mode == DefaultMode::link) {
        put_link(list.by_default);
    } else {
        append_be(psd_, list.default_mode == DefaultMode::by_entry ? kDefaultByEntry : kDefaultByEntryNoNumber, 2);
    }
    put_link(list.timeout);
    psd_.push_back(wait_byte(list.wait));
    psd_.push_back(static_cast<u8>((list.plays & 0x7FU) | (list.finish_item ? kFinishItem : 0U)));
    append_be(psd_, numbers_.number_of(list.item), 2);
    for (const Link& link : list.choices) {
        put_link(link);
    }
    if (areas) {
        for (const Link* link : {&lists_[index].previous, &lists_[index].next, &lists_[index].back, &list.by_default}) {
            put_area(link->area);
        }
        for (const Link& link : list.choices) {
            put_area(link.area);
        }
    }
}

/// Writes the type. Only a Super Video CD has the next disc and the picture.
void ControlWriter::put(usize, const EndList& list) {
    const bool svcd = form_ == ControlForm::super_video;
    psd_.push_back(kEndType);
    psd_.push_back(svcd ? list.next_disc : 0);
    append_be(psd_, svcd ? numbers_.number_of(list.picture) : 0, 2);
    psd_.insert(psd_.end(), 4, 0);
}

/// Gives each list its offset, then writes the lists and the LOT.
Result<ControlTables> ControlWriter::run() {
    usize at = 0;
    for (const ControlList& list : lists_) {
        const usize offset = at / kMultiplier;
        if (offset >= kDefaultByEntryNoNumber) {
            return fail(ErrorCode::invalid_argument, "The playback control lists are too large for the disc");
        }
        offsets_.push_back(static_cast<u16>(offset));
        at += (size_of(list) + kMultiplier - 1) / kMultiplier * kMultiplier;
    }
    ControlTables out;
    out.lot.assign(kLotBytes, 0xFF);
    put_be16(out.lot.data(), 0);
    for (usize i = 0; i < lists_.size(); ++i) {
        if (!lists_[i].hidden) {
            put_be16(&out.lot[2 * (i + 1)], offsets_[i]);
        }
        psd_.resize(static_cast<usize>(offsets_[i]) * kMultiplier, 0);
        std::visit([&](const auto& body) { put(i, body); }, lists_[i].body);
    }
    psd_.resize(at, 0);
    out.psd = std::move(psd_);
    return out;
}

/// Reads the lists. It starts at the lists of the LOT and follows the links, to find the hidden lists.
class ControlReader {
public:
    /// Makes the reader.
    ControlReader(std::span<const u8> lot, std::span<const u8> psd, const ItemNumbers& numbers, ControlForm form)
        : lot_(lot), psd_(psd), numbers_(numbers), form_(form) {}

    /// Reads all lists.
    Result<std::vector<ControlList>> run();

private:
    /// A link before the lists have their indexes: the offset of the list.
    using Offset = u16;

    /// Reads a link and remembers its list.
    Link get_link(usize at) {
        const Offset offset = be16(&psd_[at]);
        if (offset >= kDefaultByEntryNoNumber || static_cast<usize>(offset) * kMultiplier >= psd_.size()) {
            return {};
        }
        if (seen_.insert(offset).second) {
            waiting_.push_back(offset);
        }
        return {offset, {}};
    }
    /// Reads an area.
    [[nodiscard]] Area get_area(usize at) const noexcept {
        return {psd_[at], psd_[at + 1], psd_[at + 2], psd_[at + 3]};
    }
    /// Reads the links that all lists have.
    void get_keys(ControlList& list, usize at) {
        list.previous = get_link(at);
        list.next = get_link(at + 2);
        list.back = get_link(at + 4);
    }
    /// Reads the list at an offset.
    Result<void> read_list(Offset offset);
    /// Reads a play list.
    Result<void> read_play(ControlList& out, usize at);
    /// Reads a selection list.
    Result<void> read_selection(ControlList& out, usize at);

    std::span<const u8> lot_;
    std::span<const u8> psd_;
    const ItemNumbers& numbers_;
    ControlForm form_;
    std::set<Offset> seen_;
    std::vector<Offset> waiting_;
    std::map<Offset, ControlList> lists_;
    std::map<Offset, u32> ids_;
};

/// The error for a list that is not complete.
Error short_list() {
    return fail(ErrorCode::parse, "A playback control list is not complete");
}

/// Reads the head, the times and the item numbers.
Result<void> ControlReader::read_play(ControlList& out, usize at) {
    if (at + kPlayHead > psd_.size() || at + kPlayHead + 2U * psd_[at + 1] > psd_.size()) {
        return short_list();
    }
    PlayList play;
    get_keys(out, at + 4);
    play.play_time = be16(&psd_[at + 10]);
    play.wait = wait_seconds(psd_[at + 12]);
    play.pause_wait = wait_seconds(psd_[at + 13]);
    for (usize i = 0; i < psd_[at + 1]; ++i) {
        play.items.push_back(numbers_.item_of(be16(&psd_[at + kPlayHead + 2 * i])));
    }
    out.body = std::move(play);
    return {};
}

/// Reads the head, the links and then the areas, if the list has them.
Result<void> ControlReader::read_selection(ControlList& out, usize at) {
    if (at + kSelectionHead > psd_.size()) {
        return short_list();
    }
    const usize count = psd_[at + 2];
    const bool areas = psd_[at] == kSelectionTypeExtended || (form_ == ControlForm::super_video && (psd_[at + 1] & 1U));
    const usize first_area = at + kSelectionHead + 2 * count;
    if (first_area + (areas ? 4 * (kFixedAreas + count) : 0) > psd_.size()) {
        return short_list();
    }
    SelectionList list;
    list.first_number = psd_[at + 3];
    get_keys(out, at + 6);
    const u16 by_default = be16(&psd_[at + 12]);
    list.default_mode = by_default == kDefaultByEntry           ? SelectionList::DefaultMode::by_entry
                        : by_default == kDefaultByEntryNoNumber ? SelectionList::DefaultMode::by_entry_no_number
                                                                : SelectionList::DefaultMode::link;
    list.by_default = get_link(at + 12);
    list.timeout = get_link(at + 14);
    list.wait = wait_seconds(psd_[at + 16]);
    list.plays = psd_[at + 17] & 0x7FU;
    list.finish_item = (psd_[at + 17] & kFinishItem) != 0;
    list.item = numbers_.item_of(be16(&psd_[at + 18]));
    for (usize i = 0; i < count; ++i) {
        list.choices.push_back(get_link(at + kSelectionHead + 2 * i));
    }
    if (areas) {
        usize place = first_area;
        for (Link* link : {&out.previous, &out.next, &out.back, &list.by_default}) {
            link->area = get_area(place);
            place += 4;
        }
        for (Link& link : list.choices) {
            link.area = get_area(place);
            place += 4;
        }
    }
    out.body = std::move(list);
    return {};
}

/// Reads the list by its type and keeps it by its offset.
Result<void> ControlReader::read_list(Offset offset) {
    const usize at = static_cast<usize>(offset) * kMultiplier;
    if (at + kEndBytes > psd_.size()) {
        return short_list();
    }
    ControlList out;
    const u8 type = psd_[at];
    Result<void> ok;
    if (type == kPlayType) {
        out.hidden = (psd_[at + 2] & 0x80U) != 0;
        ok = read_play(out, at);
    } else if (type == kSelectionType || type == kSelectionTypeExtended) {
        out.hidden = (psd_[at + 4] & 0x80U) != 0;
        ok = read_selection(out, at);
    } else if (type == kEndType) {
        out.body = EndList{psd_[at + 1], numbers_.item_of(be16(&psd_[at + 2]))};
        out.hidden = !ids_.contains(offset);
    } else {
        return fail(ErrorCode::parse, "The playback control has a list of an unknown type");
    }
    if (ok.ok()) {
        lists_.emplace(offset, std::move(out));
    }
    return ok;
}

/// Reads the lists of the LOT, then the lists that only links find, and changes the offsets into indexes.
Result<std::vector<ControlList>> ControlReader::run() {
    if (lot_.size() < 4) {
        return fail(ErrorCode::parse, "The list ID table (LOT) is not complete");
    }
    std::vector<Offset> order;
    for (usize i = 1; 2 * i + 2 <= lot_.size(); ++i) {
        const Offset offset = be16(&lot_[2 * i]);
        if (offset != kDisabled && seen_.insert(offset).second) {
            ids_[offset] = static_cast<u32>(i);
            order.push_back(offset);
        }
    }
    for (const Offset offset : order) {
        if (auto ok = read_list(offset); !ok.ok()) {
            return ok.error();
        }
    }
    // The links to lists that are not in the LOT. Reading a list can add more of them.
    while (!waiting_.empty()) {
        const Offset offset = waiting_.back();
        waiting_.pop_back();
        order.push_back(offset);
        if (auto ok = read_list(offset); !ok.ok()) {
            return ok.error();
        }
    }
    std::map<Offset, u32> index;
    for (usize i = 0; i < order.size(); ++i) {
        index[order[i]] = static_cast<u32>(i);
    }
    /// Changes the offset in a link into the index of the list.
    const auto resolve = [&](Link& link) {
        if (link.list) {
            link.list = index.at(static_cast<Offset>(*link.list));
        }
    };
    std::vector<ControlList> out;
    for (const Offset offset : order) {
        ControlList& list = lists_.at(offset);
        for (Link* link : {&list.previous, &list.next, &list.back}) {
            resolve(*link);
        }
        if (auto* selection = std::get_if<SelectionList>(&list.body)) {
            resolve(selection->by_default);
            resolve(selection->timeout);
            std::for_each(selection->choices.begin(), selection->choices.end(), resolve);
        }
        out.push_back(std::move(list));
    }
    return out;
}

}  // namespace

/// Runs the writer.
Result<ControlTables> make_control(std::span<const ControlList> lists, const ItemNumbers& numbers, ControlForm form) {
    return ControlWriter(lists, numbers, form).run();
}

/// Runs the reader.
Result<std::vector<ControlList>> read_control(std::span<const u8> lot, std::span<const u8> psd,
                                              const ItemNumbers& numbers, ControlForm form) {
    return ControlReader(lot, psd, numbers, form).run();
}

/// Writes the head, the times of all tracks, then their contents bytes.
std::vector<u8> make_tracks(std::span<const TrackSummary> tracks) {
    std::vector<u8> out(kTableBytes, 0);
    put_text(out, 0, "TRACKSVD");
    out[8] = 1;
    out[10] = static_cast<u8>(tracks.size());
    for (usize i = 0; i < tracks.size(); ++i) {
        put_address(&out[kTracksFirst + kAddressBytes * i], fs::bcd_address(frames_of_time(tracks[i].duration)));
        out[kTracksFirst + kAddressBytes * tracks.size() + i] = to_byte(tracks[i].contents);
    }
    return out;
}

/// Writes the head and 3 bytes for each point.
std::vector<u8> make_search(std::span<const u32> sectors) {
    std::vector<u8> out(kSearchFirst + kAddressBytes * sectors.size(), 0);
    put_text(out, 0, "SEARCHSV");
    out[8] = 1;
    put_be16(&out[10], static_cast<u32>(std::min<usize>(sectors.size(), 0xFFFF)));
    out[12] = 1;
    for (usize i = 0; i < sectors.size(); ++i) {
        put_sector(&out[kSearchFirst + kAddressBytes * i], sectors[i]);
    }
    return out;
}

}  // namespace dc::vcd

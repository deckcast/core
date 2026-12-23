// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The tables of a Video CD and of a Super Video CD: INFO, ENTRIES, LOT and PSD (playback control), TRACKS.SVD and
/// SEARCH.DAT. Each table has a function that makes its bytes and a function that reads them. Sector numbers are
/// logical sectors; the tables hold them as BCD addresses. The layout is in the clean-room note
/// dub/clean-room/vcd-format.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/vcd/disc.hpp>
#include <deckcast/vcd/mpeg_stream.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::vcd {

/// The size of INFO, ENTRIES and TRACKS.SVD.
inline constexpr usize kTableBytes = 2048;
/// The size of the list ID table (LOT).
inline constexpr usize kLotBytes = 65536;

/// The sound of a segment or of a track, for its contents byte. The names are for a Video CD.
enum class SoundContents : u8 {
    none = 0,    ///< No sound.
    mono = 1,    ///< Mono. On a Super Video CD: one stream.
    stereo = 2,  ///< Stereo. On a Super Video CD: two streams.
    dual = 3,    ///< Dual channel. On a Super Video CD: surround.
};

/// The contents byte of a segment or of a Super Video CD track.
struct Contents {
    SoundContents sound{SoundContents::none};  ///< The sound.
    PictureKind picture{PictureKind::none};    ///< The pictures.
    VideoSystem system{VideoSystem::ntsc};     ///< The TV system of the pictures.
    bool continued{false};                     ///< The segment continues the item before it.
    /// Compares all fields.
    friend bool operator==(const Contents&, const Contents&) = default;
};

/// Gives the contents of a stream.
[[nodiscard]] Contents contents_of(const StreamFacts& facts, DiscKind kind) noexcept;
/// Gives the contents byte.
[[nodiscard]] u8 to_byte(const Contents& contents) noexcept;
/// Reads a contents byte.
[[nodiscard]] Contents contents_from(u8 byte) noexcept;

/// What INFO.VCD or INFO.SVD holds.
struct InfoTable {
    DiscKind kind{DiscKind::video_cd};   ///< The format.
    std::string album;                   ///< The album ID.
    u16 disc_count{1};                   ///< The number of discs in the album.
    u16 disc_number{1};                  ///< The number of this disc.
    std::vector<VideoSystem> tracks;     ///< The TV system of each track. The reader gives 98 tracks.
    u8 restriction{0};                   ///< The viewing restriction, 0 to 3.
    bool next_disc_second_track{false};  ///< The next disc starts at its second track.
    bool next_disc_second_list{false};   ///< The next disc starts at its second list.
    bool extended{false};                ///< The files EXT/LOT_X.VCD and EXT/PSD_X.VCD are there.
    u32 psd_bytes{0};                    ///< The size of the PSD. 0: no playback control.
    u32 first_segment{0};                ///< The sector of the first segment. 0: not given.
    u16 highest_list{0};                 ///< The highest list ID.
    std::vector<Contents> segments;      ///< The contents of each segment.
};

/// Makes the bytes of INFO.
[[nodiscard]] std::vector<u8> make_info(const InfoTable& info);
/// Reads INFO.
[[nodiscard]] Result<InfoTable> read_info(std::span<const u8> bytes);

/// One entry of a track.
struct EntryPlace {
    u8 track{2};    ///< The track number, 2 to 99.
    u32 sector{0};  ///< The sector of the entry.
    /// Compares all fields.
    friend bool operator==(const EntryPlace&, const EntryPlace&) = default;
};

/// Makes the bytes of ENTRIES. entries has at most kMaxEntries entries.
[[nodiscard]] std::vector<u8> make_entries(DiscKind kind, std::span<const EntryPlace> entries);
/// Reads ENTRIES.
[[nodiscard]] Result<std::vector<EntryPlace>> read_entries(std::span<const u8> bytes);

/// Where the items of the playback control are: the numbers that the lists use.
struct ItemNumbers {
    std::vector<u32> first_entry;    ///< For each track, the index of its start in ENTRIES.
    std::vector<u32> first_segment;  ///< For each segment item, the index of its first segment.

    /// Gives the play item number of an item. It gives 0 for an item that is not there.
    [[nodiscard]] u16 number_of(const PlayRef& item) const noexcept;
    /// Gives the item of a play item number. It gives nothing-items for a number that is not in use.
    [[nodiscard]] PlayRef item_of(u16 number) const noexcept;
    /// Makes the numbers from the tables of a disc.
    [[nodiscard]] static ItemNumbers from_tables(std::span<const EntryPlace> entries,
                                                 std::span<const Contents> segments);
};

/// The place where the playback control lists go.
enum class ControlForm : u8 {
    plain,        ///< PSD.VCD: no areas.
    extended,     ///< PSD_X.VCD: areas in all selection lists.
    super_video,  ///< PSD.SVD: areas in the selection lists that have one.
};

/// The bytes of the playback control.
struct ControlTables {
    std::vector<u8> lot;  ///< The list ID table, kLotBytes.
    std::vector<u8> psd;  ///< The lists.
};

/// Makes the playback control of the lists of a disc.
[[nodiscard]] Result<ControlTables> make_control(std::span<const ControlList> lists, const ItemNumbers& numbers,
                                                 ControlForm form);
/// Reads the playback control. The lists come in the order of their list IDs, then the lists that have no ID.
[[nodiscard]] Result<std::vector<ControlList>> read_control(std::span<const u8> lot, std::span<const u8> psd,
                                                            const ItemNumbers& numbers, ControlForm form);

/// One track in TRACKS.SVD.
struct TrackSummary {
    s64 duration{0};    ///< The playing time in ticks.
    Contents contents;  ///< The contents.
};

/// Makes the bytes of TRACKS.SVD.
[[nodiscard]] std::vector<u8> make_tracks(std::span<const TrackSummary> tracks);
/// Makes the bytes of SEARCH.DAT from the sector of the access point for each half second.
[[nodiscard]] std::vector<u8> make_search(std::span<const u32> sectors);

/// Gives the byte of a wait time in seconds, or of kNoEnd. Times over 60 s go to the nearest 10 s, at most 2000 s.
[[nodiscard]] u8 wait_byte(s32 seconds) noexcept;
/// Gives the wait time of a byte in seconds, or kNoEnd.
[[nodiscard]] s32 wait_seconds(u8 byte) noexcept;

}  // namespace dc::vcd

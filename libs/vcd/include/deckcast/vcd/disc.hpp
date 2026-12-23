// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The model of a Video CD 2.0 or Super Video CD: the MPEG tracks with their entries (chapters), the segment items
/// (menu pictures and short clips) and the playback control lists. All times are 90 kHz ticks, as in deckcast/dvd. The
/// facts of the format come from the clean-room note dub/clean-room/vcd-format.md.

#include <deckcast/base/mpeg_time.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace dc::vcd {

using mpeg::kTicksPerSecond;

/// The largest number of MPEG tracks on a disc.
inline constexpr usize kMaxTracks = 98;
/// The largest number of entries of one track, with its start.
inline constexpr usize kMaxTrackEntries = 99;
/// The largest number of entries of a disc.
inline constexpr usize kMaxEntries = 500;
/// The largest number of segments of a disc. One segment has kSegmentSectors sectors.
inline constexpr usize kMaxSegments = 1980;
/// The number of sectors of one segment.
inline constexpr u32 kSegmentSectors = 150;
/// The wait time that never ends.
inline constexpr s32 kNoEnd = -1;

/// The two disc formats.
enum class DiscKind : u8 {
    video_cd,        ///< Video CD 2.0: MPEG-1 video.
    super_video_cd,  ///< Super Video CD 1.0: MPEG-2 video.
};

/// The TV system of a video.
enum class VideoSystem : u8 {
    ntsc,  ///< 29.97 or 23.976 frames a second.
    pal,   ///< 25 frames a second.
};

/// One MPEG track of the disc.
struct Track {
    std::filesystem::path file;  ///< The MPEG program stream.
    std::vector<s64> entries;    ///< The entries after the start of the track, in ticks from the start. The disc gets
                                 ///< the nearest access point. The start is always entry 0.
};

/// One segment item: a menu picture, a short clip or a sound.
struct Segment {
    std::filesystem::path file;  ///< The MPEG program stream.
};

/// What a list plays.
struct PlayRef {
    /// The kind of the item.
    enum class Kind : u8 {
        nothing,  ///< Nothing plays.
        track,    ///< A track from its start.
        entry,    ///< A track from one of its entries to its end.
        segment,  ///< A segment item.
    } kind{Kind::nothing};
    u32 item{0};   ///< The index of the track or of the segment item, from 0.
    u32 entry{0};  ///< The entry of the track. 0 is the start.
    /// Compares all fields.
    friend bool operator==(const PlayRef&, const PlayRef&) = default;
};

/// An area of the screen for a pointer. The screen is 0 to 255 in both directions.
struct Area {
    u8 left{0};    ///< The left side.
    u8 top{0};     ///< The top side.
    u8 right{0};   ///< The right side.
    u8 bottom{0};  ///< The bottom side.
    /// Tells if all sides are 0: no area.
    [[nodiscard]] bool empty() const noexcept { return left == 0 && top == 0 && right == 0 && bottom == 0; }
    /// Compares all fields.
    friend bool operator==(const Area&, const Area&) = default;
};

/// A link to a list of the disc.
struct Link {
    std::optional<u32> list;  ///< The index of the list. Not set: the key does nothing.
    Area area;                ///< The screen area of the link (selection lists only).
    /// Compares all fields.
    friend bool operator==(const Link&, const Link&) = default;
};

/// Plays items one after the other, then goes to the next list.
struct PlayList {
    std::vector<PlayRef> items;  ///< The items, 1 to 255.
    s32 wait{0};                 ///< The wait after each item in seconds, or kNoEnd.
    s32 pause_wait{0};           ///< The wait at each auto-pause point in seconds, or kNoEnd.
    u32 play_time{0};            ///< The time that each item plays, in 1/15 s. 0: to its end.
    /// Compares all fields.
    friend bool operator==(const PlayList&, const PlayList&) = default;
};

/// Shows an item and lets the viewer choose a number.
struct SelectionList {
    /// What the default key does.
    enum class DefaultMode : u8 {
        link,               ///< It uses the link by_default.
        by_entry,           ///< It takes the selection of the entry that plays. The number keys also work.
        by_entry_no_number  ///< As by_entry, but the number keys do not work.
    };
    PlayRef item;                                 ///< The item that shows.
    u8 first_number{1};                           ///< The number of the first selection, 1 to 99.
    std::vector<Link> choices;                    ///< The list of each number, at most 99.
    DefaultMode default_mode{DefaultMode::link};  ///< What the default key does.
    Link by_default;                              ///< The list for the default key.
    Link timeout;                                 ///< The list after the wait. Not set: a selection at random.
    s32 wait{kNoEnd};                             ///< The wait after the item in seconds, or kNoEnd.
    u8 plays{1};                                  ///< How often the item plays, 1 to 127. 0: without an end.
    bool finish_item{false};                      ///< A key acts at the end of the item, not immediately.
    /// Compares all fields.
    friend bool operator==(const SelectionList&, const SelectionList&) = default;
};

/// Ends the playback control.
struct EndList {
    u8 next_disc{0};  ///< The number of the disc that the player asks for (Super Video CD only). 0: stop.
    PlayRef picture;  ///< The still that asks for the disc (Super Video CD only).
    /// Compares all fields.
    friend bool operator==(const EndList&, const EndList&) = default;
};

/// One playback control list.
struct ControlList {
    std::variant<PlayList, SelectionList, EndList> body;  ///< What the list does.
    Link previous;                                        ///< The list for the previous key.
    Link next;                                            ///< The list for the next key, and after a play list.
    Link back;                                            ///< The list for the return key.
    bool hidden{false};                                   ///< The viewer cannot call the list by its number.
    /// Compares all fields.
    friend bool operator==(const ControlList&, const ControlList&) = default;
};

/// A Video CD or a Super Video CD. Without lists, the disc has no playback control and the player plays its tracks.
struct Disc {
    DiscKind kind{DiscKind::video_cd};   ///< The format.
    std::string label{"VIDEO_CD"};       ///< The volume label.
    std::string publisher;               ///< The publisher of the volume.
    std::string preparer;                ///< The data preparer of the volume.
    std::string application;             ///< The path of the CD-i program, or empty.
    std::string album;                   ///< The album ID: at most 16 characters A-Z, 0-9 and _.
    u16 disc_count{1};                   ///< The number of discs in the album.
    u16 disc_number{1};                  ///< The number of this disc.
    u8 restriction{0};                   ///< The viewing restriction, 0 (none) to 3.
    bool next_disc_second_track{false};  ///< The next disc of the album starts at its second track.
    bool next_disc_second_list{false};   ///< The next disc of the album starts at its second list.
    std::vector<Track> tracks;           ///< The tracks, 1 to kMaxTracks.
    std::vector<Segment> segments;       ///< The segment items.
    std::vector<ControlList> lists;      ///< The lists. The player starts with the first one.
};

/// One result of check_disc().
struct Problem {
    /// How bad the problem is.
    enum class Level : u8 {
        warning,  ///< The disc can be made, but some players can fail.
        error,    ///< The disc cannot be made.
    } level{Level::error};
    std::string text;  ///< What is not correct.
};

/// Checks the disc model: the counts, the links, the play items, the wait times and the names. It does not read the
/// MPEG files (see check_stream()).
[[nodiscard]] std::vector<Problem> check_disc(const Disc& disc);

/// Tells if a list of problems has an error.
[[nodiscard]] bool has_errors(const std::vector<Problem>& problems) noexcept;

}  // namespace dc::vcd

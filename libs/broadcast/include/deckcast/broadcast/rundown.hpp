// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rundown: the plan of a channel with each slot filled and each start time found. A program plays a rundown. The
/// parts here have no database and no clock.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/rotation.hpp>
#include <deckcast/broadcast/schedule.hpp>
#include <deckcast/broadcast/spot_picker.hpp>

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace dc::broadcast {

using RundownItemId = s64;  ///< The key of a rundown item.

/// The largest number of days that one call can resolve.
inline constexpr s64 max_rundown_days = 31;

/// An item of the library, as the rundown needs it. The program makes it from its own library.
struct MediaItem {
    MediaId id{0};                  ///< The key in the library.
    ItemKind kind{ItemKind::song};  ///< The kind.
    std::string title;              ///< The title.
    std::string artist;             ///< The artist.
    std::string album;              ///< The album.
    std::string category;           ///< The category. An item without a category plays only from a slot of its own.
    s64 length_ms{0};               ///< The time from its start to the start of the next item.
};

/// One item of a rundown.
struct RundownItem {
    RundownItemId id{0};               ///< The key. 0 when the item is not in a database.
    ItemKind kind{ItemKind::song};     ///< The kind.
    StartMode start{StartMode::soft};  ///< How the item starts.
    s64 starts_ms{0};                  ///< The planned start, UTC.
    s64 ends_ms{0};                    ///< The planned end, UTC. The same as the start for an item with an open end.
    ShowId show{0};                    ///< The show, or 0 for automation without a show.
    ShowTimeId show_time{0};           ///< The show time, or 0.
    MediaId media{0};                  ///< The library item, or 0.
    std::string title;                 ///< The title.
    std::string artist;                ///< The artist.
    std::string album;                 ///< The album.
    std::string source;                ///< The live source or the graphic template.

    /// Tells if the item is a layer over the item before it.
    [[nodiscard]] bool secondary() const noexcept { return info_of(kind).secondary; }

    friend bool operator==(const RundownItem&, const RundownItem&) = default;
};

/// The kind of a rundown problem.
enum class RundownProblemKind : u8 {
    no_media,  ///< A slot has no item: the category is empty, or the library does not have the item.
    no_time,   ///< An item that is not a song had no time before a hard start, so the rundown does not have it.
    repeat,    ///< A song plays again too soon, because no song of the category obeyed the separation rules.
    gap,       ///< Nothing can fill this time.
};

/// A part of a rundown that a person must look at.
struct RundownProblem {
    RundownProblemKind kind{RundownProblemKind::gap};  ///< What is wrong.
    s64 from_ms{0};                                    ///< The start, UTC.
    s64 to_ms{0};                                      ///< The end, UTC. The same as the start for one item.
    std::string detail;                                ///< The category, the title or the source. It can be empty.
};

/// A rundown of some hours.
struct Rundown {
    s64 from_ms{0};  ///< The start of the first hour, UTC, or the end of the last item of the rundown before it.
    s64 to_ms{0};    ///< The end of the last hour, UTC. The last items can end after it.
    std::vector<RundownItem> items;        ///< The items in the order of their start. A graphic is after its item.
    std::vector<RundownProblem> problems;  ///< The problems in the order of their time.
};

/// Makes the rundown of a channel from its plan. The same plan, library and plays always give the same rundown, on a
/// studio computer and on a server. For one thread at a time.
class RundownMaker {
public:
    /// Takes the plan and the library. A time zone that is not valid gives an error from make().
    RundownMaker(ChannelPlan plan, std::vector<MediaItem> library);

    /// Gives the adverts of the campaigns to the breaks. A slot of the kind SlotKind::fill with this category gets the
    /// adverts of the picker first, and then the items of the category, for example the promotions of the station.
    /// The adverts of the campaigns must not be in the category, or they also play without a campaign.
    /// @param picker    The picker. It must live as long as the maker, or until a call with nullptr.
    /// @param category  The category of the breaks.
    void set_spots(SpotPicker* picker, std::string category);

    /// Records a song that played, for the separation rules. Give the plays of at least the longest rule before the
    /// first call of make(). make() records its own items.
    void record(MediaId media, s64 played_at_ms);

    /// Records the items of an earlier rundown. The next rundown starts after the last of them.
    void record(std::span<const RundownItem> items);

    /// Makes the rundown of the full local hours that contain [from_ms, to_ms). A second call that starts at the end of
    /// the first one continues it.
    ///
    /// Each show starts at its time and cuts the item before it. The clockwheel of the show, or of the channel, gives
    /// the items of each hour. A show that starts in the middle of an hour uses the slots from that time. Songs that
    /// have no time are left out, and songs from the weighted categories fill an open time.
    [[nodiscard]] Result<Rundown> make(s64 from_ms, s64 to_ms);

private:
    /// A time in one local hour with one show or no show.
    struct Part {
        const ShowInstance* show;  ///< The show, or null.
        s64 from_ms;               ///< The start.
        s64 to_ms;                 ///< The end.
        s64 into_hour_ms;          ///< The start, after the full local hour.
        bool ends_hour;            ///< The part ends at the full hour.
        bool ends_hard;            ///< A different show starts at the end.
    };

    class Builder;

    /// Gives the clockwheel of a show or of the channel, or null.
    [[nodiscard]] const Clockwheel* wheel_of(const ShowInstance* show) const;

    /// Gives the parts of an item for the rotation.
    [[nodiscard]] static RotationItem rotation_item(const MediaItem& item);

    ChannelPlan plan_;
    std::vector<MediaItem> library_;
    std::unordered_map<MediaId, usize> media_index_;
    std::vector<usize> rotated_;  ///< The library item of each item of the rotation.
    Rotation rotation_;
    SpotPicker* spots_{nullptr};    ///< Gives the adverts of the campaigns, or null.
    std::string spot_category_;     ///< The category of the breaks for the picker.
    s64 free_ms_{0};                ///< The end of the last item that has a place.
    ShowTimeId last_show_time_{0};  ///< The show of the last part, to find where a show starts.
    s64 last_original_s_{0};        ///< The event of the show of the last part.
};

}  // namespace dc::broadcast

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The clockwheels of a channel: the parts of one hour, for example a song, a jingle, the news and an advert break.
/// A clockwheel repeats in each hour of a show.

#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/rotation.hpp>
#include <deckcast/broadcast/tick_rate.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using ChannelId = s64;     ///< The key of a channel.
using ClockwheelId = s64;  ///< The key of a clockwheel. 0 for no clockwheel.

/// The kind of an item. The values are in the database: do not change them.
enum class ItemKind : u8 {
    song = 0,         ///< A music track, or a music video.
    jingle = 1,       ///< A station ID or a jingle.
    promo = 2,        ///< A promotion of a show or an event.
    advert = 3,       ///< An advertisement.
    voice_track = 4,  ///< A recorded link of a presenter.
    program = 5,      ///< A recorded program or a clip.
    live = 6,         ///< A live source, for example a studio, a remote feed or a web stream.
    graphic = 7,      ///< A picture layer over another item, for example a name, a logo or a template.
};

/// The number of item kinds.
inline constexpr usize item_kind_count = 8;

/// The properties of an item kind. One table holds the differences, so that no class for each kind is necessary.
struct ItemKindInfo {
    std::string_view name;  ///< The name in English, for logs and messages.
    bool recorded{true};    ///< The item comes from the library.
    bool secondary{false};  ///< The item plays together with the item before it, and does not move the clock.
};

/// Gives the properties of a kind.
[[nodiscard]] const ItemKindInfo& info_of(ItemKind kind) noexcept;

/// How an item starts. The values are in the database: do not change them.
enum class StartMode : u8 {
    soft = 0,  ///< The item starts when the item before it ends.
    hard = 1,  ///< The item starts at its time, and cuts the item before it.
};

/// How a slot of a clockwheel gets its items. The values are in the database: do not change them.
enum class SlotKind : u8 {
    category = 0,  ///< One item that the rotation picks from a category.
    fill = 1,      ///< Items from a category until the length is full, for example an advert break.
    item = 2,      ///< One item of the library that is always the same.
    source = 3,    ///< A live source or a graphic with a name.
};

/// One part of a clockwheel.
struct ClockSlot {
    SlotKind kind{SlotKind::category};  ///< How the slot gets its items.
    StartMode start{StartMode::soft};   ///< How the first item starts.
    s64 offset_ms{0};  ///< Hard slot: the time after the full hour. Graphic: the time after the start of its item.
    s64 length_ms{
        210'000};          ///< The length. For category, only an estimate. For a graphic, 0 is to the end of its item.
    std::string category;  ///< The category, for category and fill.
    MediaId media{0};      ///< The library item, for item.
    ItemKind item{ItemKind::live};  ///< The kind of the item, for source: live or graphic.
    std::string source;             ///< The name of the live source or of the graphic template, for source.
    std::string title;              ///< The title, for source.

    /// Tells if the slot is a graphic over the item before it.
    [[nodiscard]] bool secondary() const noexcept { return kind == SlotKind::source && info_of(item).secondary; }

    friend bool operator==(const ClockSlot&, const ClockSlot&) = default;
};

/// The parts of one hour, in their order.
struct Clockwheel {
    ClockwheelId id{0};            ///< The key. 0 for a new clockwheel.
    ChannelId channel{0};          ///< The channel. It does not change.
    std::string name;              ///< The name, for example "Daytime".
    std::vector<ClockSlot> slots;  ///< The parts.
};

/// The settings of a channel for the automation.
struct ChannelRules {
    ChannelId channel{0};        ///< The channel.
    TickRate rate;               ///< Milliseconds for radio, or the frame rate for TV.
    ClockwheelId clockwheel{0};  ///< The clockwheel when no show or no clockwheel of a show is there.
    SeparationRules separation;  ///< The minimum times between two plays.
    std::vector<CategoryWeight>
        weights;  ///< The categories that fill an open time. Empty uses all the song categories.
};

/// Gives the time after the full hour when each slot starts, from the lengths and the hard starts. A graphic has the
/// time of its item.
[[nodiscard]] std::vector<s64> nominal_offsets(const Clockwheel& wheel);

}  // namespace dc::broadcast

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rules for a change of a rundown by a person: the items after the change get new times.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/tick_rate.hpp>

#include <span>
#include <vector>

namespace dc::broadcast {

/// The time that a rundown can use.
struct RundownSpan {
    s64 from_ms{0};        ///< The start of a first item that is soft, UTC.
    s64 to_ms{0};          ///< The end, UTC. No item starts at it or after it.
    bool hard_end{false};  ///< The last item must end at the end. When false, it can end later.
};

/// The result of retime().
struct Retimed {
    std::vector<RundownItem> items;     ///< The items with their new times.
    std::vector<RundownItem> left_out;  ///< The songs that have no time before a hard start or before the end.
};

/// Gives new times to the items of a rundown from the index first. The items before it do not change,
/// but a hard start can cut them.
///
/// A soft item starts at the end of the item before it. A hard item keeps its time and cuts the item before it. A
/// graphic keeps its distance from the start of its item, and ends with it. An item of the library gets its full length
/// back when a hard start no longer cuts it.
///
/// A song that has no time is left out. An item of a different kind that has no time gives ErrorCode::conflict, because
/// a person must decide.
[[nodiscard]] Result<Retimed> retime(std::vector<RundownItem> items, usize first, const TickRate& rate,
                                     std::span<const MediaItem> library, const RundownSpan& span);

/// Gives the index after the graphics of an item.
[[nodiscard]] usize end_of_group(std::span<const RundownItem> items, usize index) noexcept;

/// Gives the index of the item before an index that is not a graphic. For the index 0, it gives 0.
[[nodiscard]] usize start_of_group_before(std::span<const RundownItem> items, usize index) noexcept;

// The next functions change the order of a rundown. The graphics of an item move with it. Each function gives the index
// of the first item that needs a new time: give it to retime().

/// Inserts an item before an index. A hard item goes to the place of its time. A graphic gets its start from the item
/// before it, and has the length ends_ms - starts_ms.
[[nodiscard]] usize insert_item(std::vector<RundownItem>& items, RundownItem item, usize index);

/// Replaces an item. A hard item with a new time goes to the place of its time.
[[nodiscard]] usize replace_item(std::vector<RundownItem>& items, RundownItem item, usize index);

/// Removes an item.
[[nodiscard]] usize remove_item(std::vector<RundownItem>& items, usize index);

/// Exchanges an item with the item before it, or with the item after it. It gives an error when an item would go before
/// a hard start that has no free time before it, because retime() would then leave the item out.
[[nodiscard]] Result<usize> move_item(std::vector<RundownItem>& items, usize index, bool earlier);

/// Finds the times between the items in which nothing is planned. Each one has the kind RundownProblemKind::gap.
[[nodiscard]] std::vector<RundownProblem> find_gaps(std::span<const RundownItem> items);

}  // namespace dc::broadcast

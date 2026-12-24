// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The night plans in the shared database of the venue. Floor and Vox open the same database, so they see the same
/// plan and need no server between them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>
#include <deckcast/venue/night_series.hpp>
#include <deckcast/venue/venue_store.hpp>

#include <string_view>
#include <vector>

namespace dc::venue {

/// The night plans in one database.
///
/// Each change of a night, a block, a moment or a handover records one change of the entity "night" with the ID of the
/// night. A program that reads such a change calls plan() again. Each change of a series, or of a night that a series
/// makes or skips, records one change of the entity "series". For one thread at a time.
class NightStore : public OpenVenueStore<NightStore> {
public:
    // Nights

    /// Adds a night and gives its ID. The night must end after its start.
    [[nodiscard]] Result<NightId> add_night(const Night& night);

    /// Changes a night.
    [[nodiscard]] Result<void> update_night(const Night& night);

    /// Removes a night with its blocks, moments and handovers. The model night of a series removes the series too.
    [[nodiscard]] Result<void> remove_night(NightId night);

    /// Gives the nights that have a part between two times, in the order of their start. The model nights of the
    /// series are not in the result.
    [[nodiscard]] Result<std::vector<Night>> nights(s64 from_ms, s64 to_ms);

    /// Gives a night with all its rows, in order. The rows are from one snapshot of the database.
    [[nodiscard]] Result<NightPlan> plan(NightId night);

    // Series: nights that repeat

    /// Repeats a night. Copies it to a model night for a new series, and gives the ID of the series. The night itself
    /// becomes the first night of the series. Gives ErrorCode::conflict when the night is already in a series.
    [[nodiscard]] Result<SeriesId> add_series(NightId night, std::string_view zone, std::string_view rule);

    /// Changes the time zone and the rule of a series. The nights that are already made do not change.
    ///
    /// To change the times, the blocks or the moments of the nights that are not made yet, change the model night
    /// with the other functions of this class.
    [[nodiscard]] Result<void> update_series(SeriesId series, std::string_view zone, std::string_view rule);

    /// Removes a series and its model night. The nights that are already made stay.
    [[nodiscard]] Result<void> remove_series(SeriesId series);

    /// Gives all the series, in the order of their IDs.
    [[nodiscard]] Result<std::vector<NightSeries>> series();

    /// Gives the nights of all the series that are not made yet and have a part between two times, in the order of
    /// their start. A night that a person skipped or removed is not in the result.
    [[nodiscard]] Result<std::vector<PlannedNight>> planned_nights(s64 from_ms, s64 to_ms);

    /// Makes the night of a series on a local date (PlannedNight::day) and gives its ID. Copies the plan and the turn
    /// settings of the model night. When a different program was first, gives the ID of its night. Gives
    /// ErrorCode::conflict for a night that a person skipped or removed, and ErrorCode::not_found when the series has
    /// no night on that date.
    [[nodiscard]] Result<NightId> make_night(SeriesId series, s64 day);

    /// Skips the night of a series on a local date, for example for a holiday. Gives ErrorCode::conflict when the
    /// night is already made: then use remove_night().
    [[nodiscard]] Result<void> skip_night(SeriesId series, s64 day);

    /// Plans a night again that a person skipped or removed. Gives ErrorCode::conflict when the night exists.
    [[nodiscard]] Result<void> restore_night(SeriesId series, s64 day);

    // Blocks and moments

    /// Adds a block to block.night and gives its ID. The block must end after its start. A block that overlaps a
    /// different block is permitted: NightPlan::problems() finds it.
    [[nodiscard]] Result<BlockId> add_block(const NightBlock& block);

    /// Changes a block. The block stays in its night.
    [[nodiscard]] Result<void> update_block(const NightBlock& block);

    /// Removes a block and its handovers. Gives ErrorCode::conflict while a handover of the block is open.
    [[nodiscard]] Result<void> remove_block(NightId night, BlockId block);

    /// Adds a moment to moment.night and gives its ID.
    [[nodiscard]] Result<MomentId> add_moment(const NightMoment& moment);

    /// Changes a moment. The moment stays in its night.
    [[nodiscard]] Result<void> update_moment(const NightMoment& moment);

    /// Removes a moment.
    [[nodiscard]] Result<void> remove_moment(NightId night, MomentId moment);

    /// Takes a waiting moment: sets it to done, and gives true. Gives false when a different program or a person was
    /// first. Only the program that gets true does the action, so each moment happens one time.
    [[nodiscard]] Result<bool> claim_moment(NightId night, MomentId moment);

    /// Moves the rest of the night: the end of the block that has the room, all the blocks after it, and the waiting
    /// moments after now_ms. When the night is late, the late block and the block that waits for it move too. A
    /// negative time makes the night earlier. It gives ErrorCode::invalid_argument, and changes nothing, when a part of
    /// the night would move into the past.
    [[nodiscard]] Result<void> move_rest(NightId night, s64 now_ms, s64 by_ms);

    // Handover

    /// Starts a handover between two blocks of the same night and gives its ID. The state, the ID and the time in the
    /// argument are not used. Gives ErrorCode::conflict when the night has an open handover.
    [[nodiscard]] Result<HandoverId> request_handover(const Handover& handover, s64 now_ms);

    /// Does an event of the handover and gives the new state. Gives ErrorCode::conflict when the event is not
    /// permitted in the state, for example because the other program was first: then read the plan again.
    ///
    /// When the handover is done, the first block ends at now_ms and the next block starts at now_ms. A next block that
    /// would end before that gets its planned length again.
    [[nodiscard]] Result<HandoverState> handover_event(NightId night, HandoverId handover, HandoverEvent event,
                                                       s64 now_ms);

private:
    friend class OpenVenueStore<NightStore>;

    /// Takes the open connection and its change log. Use open().
    explicit NightStore(Opened opened);

    /// Changes the times of the two blocks of a handover that is done.
    [[nodiscard]] Result<void> set_handover_times(const Handover& handover, s64 now_ms);

    /// Adds a night with its blocks and moments, and copies the turn settings of a different night. Gives the ID.
    [[nodiscard]] Result<NightId> add_plan(const NightPlan& plan, NightId turns_from);

    /// Locks a series until the end of the transaction and gives its calendar.
    [[nodiscard]] Result<NightCalendar> lock_series(SeriesId series);

    /// Makes the night of a series in one transaction, or gives the ID of the night that exists.
    [[nodiscard]] Result<NightId> make_locked_night(SeriesId series, s64 day);

    /// Records a night of a series that is made, or skipped when the night is 0.
    [[nodiscard]] Result<void> add_series_night(SeriesId series, s64 day, NightId night);
};

}  // namespace dc::venue

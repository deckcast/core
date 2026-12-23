// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The night plans in the shared database of the venue. Floor and Vox open the same database, so they see the same
/// plan and need no server between them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/venue/night.hpp>

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace dc::venue {

/// The name of the module in the schema versions and in the change log.
inline constexpr std::string_view module = "venue";

/// The night plans in one database.
///
/// Each change of a night, a block, a moment or a handover records one change of the entity "night" with the ID of the
/// night. A program that reads such a change calls plan() again. For one thread at a time.
class NightStore : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "vox".
    [[nodiscard]] static Result<std::unique_ptr<NightStore>> open(const db::Config& config,
                                                                  std::string_view origin = {});

    /// Uses a connection that is already open, for example from db::open_profile().
    [[nodiscard]] static Result<std::unique_ptr<NightStore>> open(std::unique_ptr<db::Connection> connection,
                                                                  std::string_view origin = {});

    // Nights

    /// Adds a night and gives its ID. The night must end after its start.
    [[nodiscard]] Result<NightId> add_night(const Night& night);

    /// Changes a night.
    [[nodiscard]] Result<void> update_night(const Night& night);

    /// Removes a night with its blocks, moments and handovers.
    [[nodiscard]] Result<void> remove_night(NightId night);

    /// Gives the nights that have a part between two times, in the order of their start.
    [[nodiscard]] Result<std::vector<Night>> nights(s64 from_ms, s64 to_ms);

    /// Gives a night with all its rows, in order. The rows are from one snapshot of the database.
    [[nodiscard]] Result<NightPlan> plan(NightId night);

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
    /// Takes the open connection and its change log. Use open().
    explicit NightStore(Opened opened);

    /// Records a change of a night.
    [[nodiscard]] Result<void> night_changed(NightId night, db::ChangeType type = db::ChangeType::update);

    /// Runs an INSERT, records the change of the night and gives the new ID, in one transaction. A night ID of 0
    /// records the new row as a new night.
    [[nodiscard]] Result<s64> insert(NightId night, std::string_view sql, std::initializer_list<db::Value> values);

    /// Changes the times of the two blocks of a handover that is done.
    [[nodiscard]] Result<void> set_handover_times(const Handover& handover, s64 now_ms);
};

}  // namespace dc::venue

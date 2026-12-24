// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface to the plans of the channels. A program uses the same functions when it works alone and when it works
/// with a server: it only makes a different store.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/schedule.hpp>

#include <vector>

namespace dc::broadcast {

/// The kind of a row of a plan.
enum class PlanPart : u8 {
    channel,      ///< A Channel, with all its rows.
    show,         ///< A Show, with its show times and their changes.
    show_time,    ///< A ShowTime, with its changes.
    show_change,  ///< A ShowChange.
    clockwheel,   ///< A Clockwheel. The shows and the channel that use it then have no clockwheel.
};

/// The plans of the channels.
///
/// The public functions check the values one time for all the stores. A derived store only reads and writes the rows.
/// For one thread at a time.
class PlanStore {
public:
    PlanStore(const PlanStore&) = delete;
    PlanStore& operator=(const PlanStore&) = delete;

    /// Closes the store.
    virtual ~PlanStore();

    /// Gives all the channels, in the order of their names.
    [[nodiscard]] virtual Result<std::vector<Channel>> channels() = 0;

    /// Gives the full plan of a channel, from one state of the data.
    [[nodiscard]] virtual Result<ChannelPlan> plan(ChannelId channel) = 0;

    /// Gives the events of a channel that have a part in [from_ms, to_ms). See ChannelPlan::instances().
    [[nodiscard]] Result<std::vector<ShowInstance>> instances(ChannelId channel, s64 from_ms, s64 to_ms);

    /// Adds a channel when its key is 0, else changes it. Gives the key. The other save() functions work in the same
    /// way. A value that is not valid gives ErrorCode::invalid_argument, and a key that does not exist gives
    /// ErrorCode::not_found.
    [[nodiscard]] Result<ChannelId> save(const Channel& channel);

    /// Adds or changes a show. A clockwheel that is not of the same channel gives ErrorCode::not_found.
    [[nodiscard]] Result<ShowId> save(const Show& show);

    /// Adds or changes a show time. It checks the repeat rule.
    [[nodiscard]] Result<ShowTimeId> save(const ShowTime& time);

    /// Adds or changes a show change. A second change of the same event gives ErrorCode::conflict.
    [[nodiscard]] Result<ShowChangeId> save(const ShowChange& change);

    /// Adds or changes a clockwheel with all its slots.
    [[nodiscard]] Result<ClockwheelId> save(const Clockwheel& wheel);

    /// Sets the settings of a channel for the automation. Gives the key of the channel.
    [[nodiscard]] Result<ChannelId> save(const ChannelRules& rules);

    /// Removes a row and all the rows below it.
    [[nodiscard]] virtual Result<void> remove(PlanPart part, s64 id) = 0;

protected:
    /// Makes the base part of a store.
    PlanStore() = default;

    /// Writes a channel that is valid. A key of 0 adds it. Gives the key.
    [[nodiscard]] virtual Result<ChannelId> write(const Channel& channel) = 0;

    /// Writes a show that is valid.
    [[nodiscard]] virtual Result<ShowId> write(const Show& show) = 0;

    /// Writes a show time that is valid.
    [[nodiscard]] virtual Result<ShowTimeId> write(const ShowTime& time) = 0;

    /// Writes a show change that is valid.
    [[nodiscard]] virtual Result<ShowChangeId> write(const ShowChange& change) = 0;

    /// Writes a clockwheel that is valid, and replaces its slots.
    [[nodiscard]] virtual Result<ClockwheelId> write(const Clockwheel& wheel) = 0;

    /// Writes the settings of a channel that are valid.
    [[nodiscard]] virtual Result<ChannelId> write(const ChannelRules& rules) = 0;
};

}  // namespace dc::broadcast

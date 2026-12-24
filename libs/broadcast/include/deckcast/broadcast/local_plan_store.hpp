// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The plans of the channels in a database. Air and Roll use it when they work without a server, and Backline uses it
/// for the plans of all the channels.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/plan_store.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The name of the module in the schema versions and in the change log.
inline constexpr std::string_view module = "broadcast";

/// The plans in one database.
///
/// Each change of a channel or of a row below it records one change of the entity "channel" with the key of the
/// channel. A program that reads such a change calls plan() again.
class LocalPlanStore final : public PlanStore, public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<LocalPlanStore>> open(const db::Config& config,
                                                                      std::string_view origin = {});

    /// Uses a connection that is already open, for example from db::open_profile().
    [[nodiscard]] static Result<std::unique_ptr<LocalPlanStore>> open(std::unique_ptr<db::Connection> connection,
                                                                      std::string_view origin = {});

    /// Reads the channels.
    [[nodiscard]] Result<std::vector<Channel>> channels() override;

    /// Reads all the tables of the plan in one snapshot of the database.
    [[nodiscard]] Result<ChannelPlan> plan(ChannelId channel) override;

    /// Removes a row. The foreign keys remove the rows below it.
    [[nodiscard]] Result<void> remove(PlanPart part, s64 id) override;

protected:
    /// Writes the row of a channel.
    [[nodiscard]] Result<ChannelId> write(const Channel& channel) override;

    /// Writes the row of a show.
    [[nodiscard]] Result<ShowId> write(const Show& show) override;

    /// Writes the row of a show time.
    [[nodiscard]] Result<ShowTimeId> write(const ShowTime& time) override;

    /// Writes the row of a show change.
    [[nodiscard]] Result<ShowChangeId> write(const ShowChange& change) override;

    /// Writes the row of a clockwheel and the rows of its slots.
    [[nodiscard]] Result<ClockwheelId> write(const Clockwheel& wheel) override;

    /// Writes the row of the settings and the rows of the weights.
    [[nodiscard]] Result<ChannelId> write(const ChannelRules& rules) override;

private:
    /// Takes the open connection and its change log. Use open().
    explicit LocalPlanStore(Opened opened);

    /// Gives the channel of a row, or ErrorCode::not_found.
    [[nodiscard]] Result<ChannelId> channel_of(PlanPart part, s64 id);

    /// Reads the settings of a channel. A channel without a row has the default settings.
    [[nodiscard]] Result<ChannelRules> rules_of(ChannelId channel);

    /// Reads the clockwheels of a channel with their slots.
    [[nodiscard]] Result<std::vector<Clockwheel>> clockwheels_of(ChannelId channel);

    /// Checks that a clockwheel is of a channel. The key 0 is always correct.
    [[nodiscard]] Result<void> check_clockwheel(ChannelId channel, ClockwheelId wheel);

    /// Adds a row below a parent and gives its key, and records the change of the channel, in one transaction.
    [[nodiscard]] Result<s64> insert(PlanPart parent, s64 parent_id, std::string_view sql,
                                     std::initializer_list<db::Value> values);

    /// Changes a row and gives its key, and records the change of the channel, in one transaction.
    [[nodiscard]] Result<s64> update(PlanPart part, s64 id, std::string_view sql,
                                     std::initializer_list<db::Value> values);
};

}  // namespace dc::broadcast

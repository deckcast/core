// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The triggers of a channel in a database.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/trigger.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The triggers of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "trigger" with the key of the trigger.
class TriggerStore final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<TriggerStore>> open(const db::Config& config,
                                                                    std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<TriggerStore>> open(std::unique_ptr<db::Connection> connection,
                                                                    std::string_view origin = {});

    /// Adds a trigger when its key is 0, or changes it, and gives its key. The values must obey check().
    [[nodiscard]] Result<TriggerId> save(const Trigger& trigger);

    /// Removes a trigger.
    [[nodiscard]] Result<void> remove(TriggerId trigger);

    /// Gives the triggers of a channel in the order of their keys, for a TriggerMap.
    [[nodiscard]] Result<std::vector<Trigger>> triggers(ChannelId channel);

private:
    /// Takes the open connection and its change log. Use open().
    explicit TriggerStore(Opened opened);
};

}  // namespace dc::broadcast

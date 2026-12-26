// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The inbox of a channel in a database: the messages of the listeners and viewers, and their moderation.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/moderation.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The messages of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "inbox" with the key of the channel. The messages hold personal data, so the station
/// must remove old messages with remove_before(). The database removes the messages together with their channel.
class Inbox final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<Inbox>> open(const db::Config& config, std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<Inbox>> open(std::unique_ptr<db::Connection> connection,
                                                             std::string_view origin = {});

    /// Adds a new message. The rules give its state: MessageState::waiting or MessageState::held.
    ///
    /// Outside services can send a message two times. A message with the same MessageKind and outside key as an earlier
    /// one gives the earlier message and changes nothing.
    /// @param message    The message. The function ignores its key, state, reason and person.
    /// @param moderator  The rules of the channel.
    /// @return The message as it is in the database.
    [[nodiscard]] Result<Message> receive(const Message& message, const Moderator& moderator);

    /// Changes the state of a message. A change that can_change() does not permit gives ErrorCode::conflict, for
    /// example when a different person refused the message before it goes on air.
    /// @param message  The message.
    /// @param state    The new state.
    /// @param person   The name of the person, or empty for a program.
    /// @param now_ms   The time, UTC.
    [[nodiscard]] Result<void> change(MessageId message, MessageState state, std::string_view person, s64 now_ms);

    /// Gives the messages of a channel from [from_ms, to_ms), the newest first.
    /// @param channel  The channel.
    /// @param from_ms  The start, UTC.
    /// @param to_ms    The end, UTC.
    /// @param state    Only messages with this state, or all.
    [[nodiscard]] Result<std::vector<Message>> messages(ChannelId channel, s64 from_ms, s64 to_ms,
                                                        std::optional<MessageState> state = std::nullopt);

    /// Removes the messages that came before a time, and gives their number.
    [[nodiscard]] Result<s64> remove_before(ChannelId channel, s64 before_ms);

    /// Removes all the messages of a sender, for example when the sender asks for it, and gives their number.
    [[nodiscard]] Result<s64> remove_sender(ChannelId channel, std::string_view sender);

private:
    /// Takes the open connection and its change log. Use open().
    explicit Inbox(Opened opened);

    /// Runs a DELETE with the channel and one value, and records the change when rows went away.
    [[nodiscard]] Result<s64> remove_where(std::string_view sql, ChannelId channel, const db::Value& value);
};

}  // namespace dc::broadcast

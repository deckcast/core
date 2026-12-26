// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The messages of the listeners and viewers, and the rules that find the messages that a person must examine before
/// they go on air. These parts have no database and no clock.

#include <deckcast/base/types.hpp>
#include <deckcast/base/word_filter.hpp>
#include <deckcast/broadcast/clockwheel.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::broadcast {

using MessageId = s64;  ///< The key of a message.

/// How a message came to the station. The values are in the database: do not change them.
enum class MessageKind : u8 {
    text = 0,    ///< A text message of a telephone.
    email = 1,   ///< An email.
    voice = 2,   ///< A voice message. The message names its file.
    social = 3,  ///< A message of a social network or of a chat.
    web = 4,     ///< A message from the web page or the app of the station.
};

/// The state of a message. The values are in the database: do not change them.
enum class MessageState : u8 {
    waiting = 0,   ///< No person examined it.
    held = 1,      ///< No person examined it, and a rule found a problem.
    approved = 2,  ///< It can go on air.
    used = 3,      ///< It was on air.
    refused = 4,   ///< It must not go on air.
};

/// The problems that the rules can find. The values are in the database: do not change them.
enum class HoldReason : u8 {
    none = 0,            ///< No problem.
    blocked_sender = 1,  ///< A person blocked the sender.
    blocked_word = 2,    ///< The text has a word of the list.
    link = 3,            ///< The text has a link.
    too_many = 4,        ///< The sender sent too many messages.
};

/// A message to the station.
struct Message {
    MessageId id{0};                            ///< The key. 0 for a new message.
    ChannelId channel{0};                       ///< The channel.
    MessageKind kind{MessageKind::text};        ///< How it came.
    std::string outside_id;                     ///< The key in the outside service, or empty.
    std::string sender;                         ///< The telephone number, the address or the account.
    std::string name;                           ///< The name that the sender gave, or empty.
    std::string text;                           ///< The text. The database keeps at most 2000 bytes.
    std::string file;                           ///< The file of a voice message or of a picture, or empty.
    MediaId request{0};                         ///< The song that the sender wants, or 0.
    s64 received_ms{0};                         ///< The time, UTC.
    MessageState state{MessageState::waiting};  ///< The state.
    HoldReason reason{HoldReason::none};        ///< Why a rule held the message.
    std::string person;                         ///< The person who changed the state last.
    s64 changed_ms{0};                          ///< The time of this change, UTC, or 0.

    friend bool operator==(const Message&, const Message&) = default;
};

/// The rules of a channel for new messages.
struct ModerationRules {
    std::vector<std::string> blocked_senders;  ///< Senders whose messages are held. The case is not important.
    std::vector<std::string> blocked_words;  ///< Words or groups of words. The case and the accents are not important.
    bool hold_links{true};                   ///< Holds a text with a link.
    s64 max_messages{10};                    ///< The largest number of messages of a sender in the time. 0 for all.
    s64 window_ms{600'000};                  ///< The time for max_messages.
};

/// Applies the rules to new messages. Make one object, and use it for many messages.
class Moderator {
public:
    /// Prepares the lists.
    explicit Moderator(ModerationRules rules);

    /// Finds the first problem of a message.
    /// @param message  The new message.
    /// @param earlier  The number of messages of the sender in the time ModerationRules::window_ms before it.
    [[nodiscard]] HoldReason check(const Message& message, s64 earlier) const;

    /// Gives the rules.
    [[nodiscard]] const ModerationRules& rules() const noexcept { return rules_; }

private:
    ModerationRules rules_;
    text::WordFilter words_;  ///< The blocked words.
};

/// Tells if a person can change the state of a message. A message that was on air stays used, and no message goes back
/// to a state before the examination.
[[nodiscard]] bool can_change(MessageState from, MessageState to) noexcept;

}  // namespace dc::broadcast

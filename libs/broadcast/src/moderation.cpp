// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/moderation.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <utility>

namespace dc::broadcast {

/// Prepares the words one time.
Moderator::Moderator(ModerationRules rules) : rules_(std::move(rules)), words_(rules_.blocked_words) {}

/// The most important problem is first.
HoldReason Moderator::check(const Message& message, s64 earlier) const {
    const auto same = [&message](const std::string& sender) { return text::same_name_ascii(sender, message.sender); };
    if (std::any_of(rules_.blocked_senders.begin(), rules_.blocked_senders.end(), same)) {
        return HoldReason::blocked_sender;
    }
    // The name also goes on air.
    if (words_.finds(message.name) || words_.finds(message.text)) {
        return HoldReason::blocked_word;
    }
    if (rules_.hold_links && text::has_link(message.text)) {
        return HoldReason::link;
    }
    const bool too_many = rules_.max_messages > 0 && !message.sender.empty() && earlier >= rules_.max_messages;
    return too_many ? HoldReason::too_many : HoldReason::none;
}

/// The same state is not a change.
bool can_change(MessageState from, MessageState to) noexcept {
    switch (to) {
        case MessageState::approved: return from != MessageState::approved && from != MessageState::used;
        case MessageState::refused: return from != MessageState::refused && from != MessageState::used;
        case MessageState::used: return from == MessageState::approved;
        default: return false;
    }
}

}  // namespace dc::broadcast

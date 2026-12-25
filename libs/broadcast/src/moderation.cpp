// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/moderation.hpp>

#include <deckcast/base/latin_text.hpp>
#include <deckcast/base/text.hpp>

#include <algorithm>
#include <utility>

namespace dc::broadcast {

namespace {

/// Gives the text in small letters without accents, with one space between two words and at each end. Then a search
/// finds only full words. Letters that are not Latin stay as they are.
std::string compare_form(std::string_view text) {
    std::string out = " ";
    for (usize i = 0; i < text.size();) {
        const u32 cp = text::next_code_point(text, i);
        const std::string_view simple = cp >= 0x80 ? text::ascii_of(cp) : std::string_view();
        if (cp >= 0x80 && simple.empty()) {
            text::put_utf8(out, cp);
            continue;
        }
        const auto ascii = static_cast<char>(cp < 0x80 ? cp : 0);
        for (const char c : cp < 0x80 ? std::string_view(&ascii, 1) : simple) {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out += c;
            } else if (c >= 'A' && c <= 'Z') {
                out += static_cast<char>(c - 'A' + 'a');
            } else if (out.back() != ' ') {
                out += ' ';
            }
        }
    }
    return out.back() == ' ' ? out : out + ' ';
}

/// Tells if the text has the start of a web address.
bool has_link(std::string_view text) {
    const std::string lower = text::ascii_lower(text);
    return lower.find("://") != std::string::npos || lower.find("www.") != std::string::npos;
}

}  // namespace

/// Changes the words one time. A word without letters and numbers is not useful.
Moderator::Moderator(ModerationRules rules) : rules_(std::move(rules)) {
    for (const std::string& word : rules_.blocked_words) {
        if (std::string form = compare_form(word); form != " ") {
            words_.push_back(std::move(form));
        }
    }
}

/// The most important problem is first.
HoldReason Moderator::check(const Message& message, s64 earlier) const {
    const auto same = [&message](const std::string& sender) { return text::same_name_ascii(sender, message.sender); };
    if (std::any_of(rules_.blocked_senders.begin(), rules_.blocked_senders.end(), same)) {
        return HoldReason::blocked_sender;
    }
    // The name also goes on air.
    const std::string form = compare_form(message.name) + compare_form(message.text);
    if (std::any_of(words_.begin(), words_.end(),
                    [&form](const std::string& word) { return form.find(word) != std::string::npos; })) {
        return HoldReason::blocked_word;
    }
    if (rules_.hold_links && has_link(message.text)) {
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

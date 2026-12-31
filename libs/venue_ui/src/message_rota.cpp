// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/message_rota.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_ui {

/// Compares the IDs and not the times, because the clocks of two computers are different.
void MessageRota::update(const GuestInbox& inbox, s64 now_ms) {
    std::vector<venue::GuestMessage> approved;
    std::ranges::copy_if(inbox.messages, std::back_inserter(approved), &venue::GuestMessage::can_show);
    std::ranges::stable_sort(approved, {}, &venue::GuestMessage::changed_ms);
    const auto is_approved = [&approved](venue::GuestMessageId id) {
        return std::ranges::find(approved, id, &venue::GuestMessage::id) != approved.end();
    };

    const bool first_list = inbox.night != night_;
    night_ = inbox.night;
    if (first_list) {
        waiting_.clear();
    } else {
        std::erase_if(waiting_, [&](const venue::GuestMessage& m) { return !is_approved(m.id); });
        std::ranges::copy_if(approved, std::back_inserter(waiting_), [this](const venue::GuestMessage& m) {
            return std::ranges::find(seen_, m.id) == seen_.end();
        });
    }
    seen_.clear();
    std::ranges::transform(approved, std::back_inserter(seen_), &venue::GuestMessage::id);

    if (current_ && !is_approved(current_->message.id)) {
        // A message that is over is not on the screens, and a message of the staff can be there.
        if (now_ms < current_->ends_ms) {
            hide_();
        }
        current_.reset();
    }
    tick(now_ms);
}

/// Puts the present message back at the start of the list.
void MessageRota::set_held(bool held, s64 now_ms) {
    if (held == held_) {
        return;
    }
    held_ = held;
    if (held && current_ && now_ms < current_->ends_ms) {
        hide_();
        waiting_.insert(waiting_.begin(), std::move(current_->message));
        current_.reset();
    }
    tick(now_ms);
}

/// The screens remove a message at its end, so only the next one is necessary here.
void MessageRota::tick(s64 now_ms) {
    if (current_ && now_ms < current_->ends_ms) {
        return;
    }
    current_.reset();
    if (!held_ && !waiting_.empty()) {
        current_ = Current{std::move(waiting_.front()), now_ms + message_show_ms};
        waiting_.erase(waiting_.begin());
        show_(current_->message, current_->ends_ms);
    }
}

}  // namespace dc::venue_ui

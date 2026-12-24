// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/venue_player.hpp>

#include <algorithm>

namespace dc::venue {

/// Checks the part and the state before the subclass gets the item.
Result<void> VenuePlayer::load(const PlayItem& item) {
    if (item.from_ms < 0 || (item.to_ms != 0 && item.to_ms <= item.from_ms)) {
        return fail(ErrorCode::invalid_argument, "The part of the song is empty.");
    }
    if (position().state == PlayerState::playing) {
        return fail(ErrorCode::conflict, "A song plays now. Stop it first.");
    }
    return do_load(item);
}

/// Checks the state before the subclass starts.
Result<void> VenuePlayer::play() {
    if (position().state != PlayerState::ready) {
        return fail(ErrorCode::conflict, "The player has no song that is ready.");
    }
    return do_play();
}

/// A negative fade is no fade.
void VenuePlayer::stop(s64 fade_ms) {
    if (position().state != PlayerState::empty) {
        do_stop(std::max<s64>(fade_ms, 0));
    }
}

/// A negative value does not make the sound louder.
void VenuePlayer::lower(LowerReason reason, f64 by_db) {
    set_lower(reason, std::max(by_db, 0.0));
}

/// 0 is no lower sound.
void VenuePlayer::restore(LowerReason reason) {
    set_lower(reason, 0.0);
}

/// Gives the largest value of all the reasons.
f64 VenuePlayer::lowered_db() const noexcept {
    return *std::max_element(lower_db_.begin(), lower_db_.end());
}

/// Does not call the subclass when a different reason keeps the same sound.
void VenuePlayer::set_lower(LowerReason reason, f64 by_db) {
    const f64 before = lowered_db();
    lower_db_[static_cast<usize>(reason)] = by_db;
    if (const f64 after = lowered_db(); after != before) {
        do_lower(after);
    }
}

}  // namespace dc::venue

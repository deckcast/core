// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/singer_player.hpp>

#include <utility>

namespace dc::venue {

/// Loads before it takes the song, so that a file that does not open changes nothing in the list.
Result<void> SingerPlayer::start(NightId night, SongId song, s64 now_ms) {
    if (song_) {
        return fail(ErrorCode::conflict, "A singer sings now.");
    }
    auto list = store_.list(night);
    if (!list) {
        return list.error();
    }
    const SingerSong* found = list.value().song(song);
    if (found == nullptr) {
        return fail(ErrorCode::not_found, "The song is not in the night.");
    }
    PlayItem item;
    item.track = found->track;
    item.title = found->title;
    item.artist = found->artist;
    item.key_shift = found->key_shift;
    if (auto loaded = player_.load(item); !loaded) {
        return loaded;
    }
    if (auto taken = store_.start_song(night, song, player_.app(), now_ms); !taken) {
        player_.stop();
        return taken;
    }
    if (auto plays = player_.play(); !plays) {
        player_.stop();
        // The error of the player tells more than an error of the list.
        (void)store_.put_back(night, song);
        return plays;
    }
    song_ = *found;
    song_->state = SongState::playing;
    song_->app = player_.app();
    song_->started_ms = now_ms;
    return {};
}

/// A player that is empty also ended: a person removed the song in the program.
Result<std::optional<SingerSong>> SingerPlayer::update(s64 now_ms) {
    if (!song_) {
        return std::optional<SingerSong>{};
    }
    const PlayerState state = player_.position().state;
    if (state == PlayerState::playing) {
        return std::optional<SingerSong>{};
    }
    auto closed = close(now_ms);
    if (!closed) {
        return closed.error();
    }
    return std::optional<SingerSong>(std::move(closed).value());
}

/// Stops the sound first, because the list can give an error.
Result<SingerSong> SingerPlayer::finish(s64 fade_ms, s64 now_ms) {
    if (!song_) {
        return fail(ErrorCode::conflict, "No singer sings now.");
    }
    player_.stop(fade_ms);
    return close(now_ms);
}

/// Stops the sound first, because the list can give an error.
Result<void> SingerPlayer::put_back(s64 fade_ms) {
    if (!song_) {
        return fail(ErrorCode::conflict, "No singer sings now.");
    }
    player_.stop(fade_ms);
    auto done = store_.put_back(song_->night, song_->id);
    if (done || done.error().code == ErrorCode::conflict) {
        song_.reset();
    }
    return done;
}

/// Keeps the song when the database does not answer, so that the next call can try again. A conflict tells that a
/// different program put the song back: then there is nothing to try.
Result<SingerSong> SingerPlayer::close(s64 now_ms) {
    auto done = store_.finish_song(song_->night, song_->id, player_.app(), now_ms);
    if (!done && done.error().code != ErrorCode::conflict) {
        return done.error();
    }
    SingerSong song = *std::exchange(song_, std::nullopt);
    if (!done) {
        return done.error();
    }
    song.state = SongState::sung;
    song.ended_ms = now_ms;
    return song;
}

}  // namespace dc::venue

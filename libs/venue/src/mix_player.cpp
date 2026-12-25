// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/mix_player.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace dc::venue {

namespace {

/// The number of songs that the mix tries when files do not open. A disk that is gone must not block the program.
constexpr int max_tries = 8;

/// The largest time in the settings: one day.
constexpr s64 day_ms = 86'400'000;

/// Gives the time until the end of the sound, or nothing when the length is not known.
std::optional<s64> rest_ms(const PlayPosition& at) noexcept {
    if (at.length_ms <= 0) {
        return std::nullopt;
    }
    const auto rest = static_cast<f64>(at.length_ms - at.position_ms);
    return static_cast<s64>(at.speed > 0.0 ? rest / at.speed : rest);
}

/// Gives the part of a song from its start to the end of the file.
PlayItem item_of(const PoolSong& song) {
    PlayItem item;
    item.track = song.track;
    item.title = song.title;
    item.artist = song.artist;
    item.from_ms = song.start_ms;
    return item;
}

}  // namespace

/// Refuses a second start, because the program would lose the first song.
Result<PoolSong> MixPlayer::start(const MixTarget& target, s64 now_ms) {
    if (song_) {
        return fail(ErrorCode::conflict, "The mix plays now.");
    }
    return change(target, now_ms);
}

/// A player that is empty also ended: a person removed the song in the program.
Result<std::optional<PoolSong>> MixPlayer::update(s64 now_ms) {
    if (!song_) {
        return std::optional<PoolSong>{};
    }
    const PlayPosition at = players_[active_]->position();
    const auto rest = rest_ms(at);
    if (at.state == PlayerState::playing && (!rest || *rest > fade_ms_)) {
        return std::optional<PoolSong>{};
    }
    auto next = change({song_->bpm, song_->key}, now_ms);
    if (!next) {
        return next.error();
    }
    return std::optional<PoolSong>(std::move(next).value());
}

/// Uses the tempo of the song that plays.
Result<PoolSong> MixPlayer::skip(s64 now_ms) {
    if (!song_) {
        return fail(ErrorCode::conflict, "The mix does not play.");
    }
    return change({song_->bpm, song_->key}, now_ms);
}

/// Stops the two players, because one of them can still fade.
void MixPlayer::stop(s64 fade_ms) {
    for (VenuePlayer* player : players_) {
        player->stop(fade_ms);
    }
    song_.reset();
}

/// The free player can still fade when a person skips two songs quickly. Its fade then ends at once.
Result<PoolSong> MixPlayer::change(const MixTarget& target, s64 now_ms) {
    VenuePlayer& free = *players_[1 - active_];
    free.stop();
    for (int i = 0; i < max_tries; ++i) {
        const auto next = source_.next(target, now_ms);
        if (!next) {
            break;
        }
        if (!free.load(item_of(*next))) {
            source_.failed(*next);
            continue;
        }
        if (auto plays = free.play(); !plays) {
            // The sound device has a problem, not the song. A different song does not help.
            free.stop();
            song_.reset();
            return plays.error();
        }
        players_[active_]->stop(fade_ms_);
        active_ = 1 - active_;
        song_ = *next;
        source_.started(*next, now_ms);
        return *next;
    }
    // The song that plays can go on to its end, but the mix is finished.
    song_.reset();
    return fail(ErrorCode::not_found, "The list has no song that can play.");
}

/// A value outside the range gives the default.
void FillerSettings::bind(SettingsMap& map, std::string_view prefix) {
    const auto key = [&](std::string_view name) { return std::string(prefix).append(".").append(name); };
    map.bind(key("between_singers"), between_singers)
        .bind(key("when_nobody_waits"), when_nobody_waits)
        .bind(key("after_song_ms"), after_song_ms, {0, day_ms})
        .bind(key("tell_host_after_ms"), tell_host_after_ms, {0, day_ms});
}

/// The time without singers starts at the end of the last song.
FillerState filler_state(const SingerList& list, const FillerSettings& settings, s64 since_ms, s64 now_ms) {
    FillerState state;
    if (list.playing() != nullptr) {
        return state;
    }
    s64 quiet_since = since_ms;
    bool sung = false;
    for (const SingerSong& song : list.songs) {
        if (song.state == SongState::sung) {
            quiet_since = std::max(quiet_since, song.ended_ms);
            sung = true;
        }
    }
    state.nobody = TurnRule::of(list.settings.kind).turns(list, now_ms).empty();
    // Before the first singer there is no last word to wait for.
    const bool quiet = !sung || now_ms - quiet_since >= settings.after_song_ms;
    state.play = quiet && (state.nobody ? settings.when_nobody_waits : settings.between_singers);
    state.tell_host =
        state.nobody && settings.tell_host_after_ms > 0 && now_ms - quiet_since >= settings.tell_host_after_ms;
    return state;
}

/// Uses the rule of the room, so that a late singer keeps the room.
bool guests_select(const NightPlan& plan, std::string_view app, s64 now_ms) noexcept {
    const NightBlock* block = plan.current_block(now_ms);
    return block != nullptr && block->kind == BlockKind::jukebox && (block->app.empty() || block->app == app);
}

}  // namespace dc::venue

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The singers of a night, their songs, and the rules that decide who is next. The types hold data only, and the rules
/// do not read a clock or a database. Thus Floor and Vox show the same list.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC.

#include <deckcast/base/types.hpp>
#include <deckcast/venue/night.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue {

/// The ID of a singer or of a song of a singer. 0 is no row.
using SingerId = s64;
using SongId = s64;

/// A person, or a group that sings together, in one night.
struct Singer {
    SingerId id{0};     ///< The ID.
    NightId night{0};   ///< The night.
    std::string name;   ///< The name on the screens.
    std::string note;   ///< A note for the host. Do not show it to guests.
    s64 place{0};       ///< The place in the list, from 1. The store sets it.
    bool held{false};   ///< The singer is away. The singer keeps the place but gets no turn.
    s64 turns_sung{0};  ///< The number of songs that the singer finished in this night. The store counts them.
};

/// The state of a song. The numbers are in the database: do not change them.
enum class SongState : u8 {
    waiting = 0,  ///< In the list.
    playing = 1,  ///< A program plays it now.
    sung = 2,     ///< Finished.
};

/// A song that a singer wants to sing.
struct SingerSong {
    SongId id{0};                         ///< The ID.
    NightId night{0};                     ///< The night.
    SingerId singer{0};                   ///< The singer.
    s64 track{0};                         ///< The track in the library, or 0 for a song that is not in the library.
    std::string title;                    ///< The title.
    std::string artist;                   ///< The artist.
    s64 key_shift{0};                     ///< The change of the key in semitones, from -12 to 12.
    s64 length_ms{0};                     ///< The length, or 0 when it is not known.
    s64 place{0};                         ///< The place in the songs of the singer, from 1. The store sets it.
    SongState state{SongState::waiting};  ///< The state.
    std::string app;                      ///< The program that plays or played it. Only this program counts the play.
    s64 queued_ms{0};                     ///< When the singer asked for it. A skip can make it later.
    s64 started_ms{0};                    ///< When it started, or 0.
    s64 ended_ms{0};                      ///< When it ended, or 0.
};

/// The rule that decides who is next. The numbers are in the database: do not change them.
enum class TurnKind : u8 {
    rotation = 0,        ///< Each singer in turn, one song each.
    arrival = 1,         ///< The songs in the order in which the singers asked.
    between_tracks = 2,  ///< Each singer in turn, with a number of DJ tracks before each one.
};

/// The settings of the turns of a night.
struct TurnSettings {
    TurnKind kind{TurnKind::rotation};  ///< The rule.
    SingerId next{0};                   ///< The singer whose turn is next. 0 is the first singer in the list.
    s64 tracks_between{5};              ///< For between_tracks: the number of DJ tracks before each singer.
    s64 track_ms{240'000};              ///< The usual length of a song. For DJ tracks, and for songs with no length.
    s64 change_ms{20'000};              ///< The time between the end of a song and the start of the next singer.
    s64 stop_ms{0};                     ///< No singer starts at this time or later. 0 is no limit.
};

/// The singers of one night with their songs.
struct SingerList {
    NightId night{0};               ///< The night.
    TurnSettings settings;          ///< The settings of the turns.
    std::vector<Singer> singers;    ///< The singers, in the order of their places.
    std::vector<SingerSong> songs;  ///< The songs, in the order of their places and then their IDs.

    /// Finds a singer, or gives nullptr.
    [[nodiscard]] const Singer* singer(SingerId id) const noexcept;

    /// Finds a song, or gives nullptr.
    [[nodiscard]] const SingerSong* song(SongId id) const noexcept;

    /// Gives the song that plays, or nullptr.
    [[nodiscard]] const SingerSong* playing() const noexcept;

    /// Gives the singer after a singer, and the first singer after the last one. Gives 0 when there is no other singer.
    [[nodiscard]] SingerId singer_after(SingerId id) const noexcept;
};

/// One turn that is planned.
struct Turn {
    const SingerSong* song;  ///< The song, in the list that gave the turn.
    const Singer* singer;    ///< The singer, in the same list.
    s64 starts_ms;           ///< When the turn starts, approximately.
    bool in_time;            ///< False when the turn starts at TurnSettings::stop_ms or later.
};

/// The base class of the rules. It does the parts that are the same for all rules: it leaves out the singers that are
/// held and the songs that are sung, and it calculates the times. A subclass gives the order.
class TurnRule {
public:
    TurnRule(const TurnRule&) = delete;
    TurnRule& operator=(const TurnRule&) = delete;

    /// Destroys the object of the subclass.
    virtual ~TurnRule() = default;

    /// Gives the rule of a kind. A kind that is not known gives the rotation.
    [[nodiscard]] static const TurnRule& of(TurnKind kind) noexcept;

    /// Gives all the turns that are planned, the next one first. The list must stay while the result is in use.
    [[nodiscard]] std::vector<Turn> turns(const SingerList& list, s64 now_ms) const;

    /// What the store writes when the host skips the next turn.
    struct Skip {
        SingerId next;                 ///< The new value of TurnSettings::next.
        std::optional<s64> queued_ms;  ///< The new value of SingerSong::queued_ms, or nothing to keep it.
    };

    /// Gives the result of a skip of the song of the next turn. The singer keeps the song and sings it later.
    [[nodiscard]] virtual Skip skip(const SingerList& list, const SingerSong& song, s64 now_ms) const;

protected:
    /// The songs of one singer that wait, in order.
    using Queue = std::vector<const SingerSong*>;

    /// Only a rule makes the base.
    TurnRule() = default;

    /// Puts the songs in the order of the turns. Each queue has one song or more. The first queue is of the singer
    /// whose turn is next, and the other queues are in the order of the list.
    [[nodiscard]] virtual Queue arrange(const std::vector<Queue>& queues) const = 0;

    /// Gives the time between two singers.
    [[nodiscard]] virtual s64 gap_ms(const TurnSettings& settings) const noexcept { return settings.change_ms; }
};

}  // namespace dc::venue

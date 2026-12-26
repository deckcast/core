// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The songs that guests and listeners request, in a dc_db database. A list holds the requests for one program or one
/// place, for example "floor". All the programs that open the same database and the same list see the same requests.
///
/// The store keeps the song, the name, the note, the time and the state of a request, and one vote of each guest. The
/// rules of a program (which songs, which words) stay in the program.
///
/// All times are in milliseconds since 1970-01-01 00:00 UTC. The store does not read a clock.

#include <deckcast/base/result.hpp>
#include <deckcast/base/settings_map.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/library/library.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc::library {

using RequestId = s64;  ///< The ID of a song request.

/// The name of the module of the requests, in the schema versions and in the change log.
inline constexpr std::string_view request_module = "song_requests";

/// The state of a request. The values are in the database: do not change them.
enum class RequestState : u8 {
    waiting = 0,   ///< No person examined it.
    accepted = 1,  ///< It will play.
    played = 2,    ///< It played. This is the last state.
    declined = 3,  ///< It will not play.
};

/// Tells if a person or a program can change the state of a request. A played request stays played, and the same state
/// is not a change.
[[nodiscard]] bool can_change(RequestState from, RequestState to) noexcept;

/// Tells if a request is open: it waits, or it is accepted and did not play.
[[nodiscard]] constexpr bool is_open(RequestState state) noexcept {
    return state == RequestState::waiting || state == RequestState::accepted;
}

/// A song that a guest wants.
struct SongRequest {
    RequestId id{0};                            ///< The ID. 0 for a new request.
    TrackId track{0};                           ///< The track in the library, or 0 for a song that is not in it.
    std::string title;                          ///< The title. A request needs one.
    std::string artist;                         ///< The artist, or empty.
    std::string guest;                          ///< The key of the guest, for example of the phone. At most 100 bytes.
    std::string name;                           ///< The name that the guest gave, or empty.
    std::string note;                           ///< The text that the guest wrote with the request, or empty.
    s64 at_ms{0};                               ///< When the guest made the request.
    RequestState state{RequestState::waiting};  ///< The state.
    s64 changed_ms{0};                          ///< When the state changed last. For a new request, it is at_ms.
    s64 votes{0};                               ///< The number of guests that want the song, with the first one.

    friend bool operator==(const SongRequest&, const SongRequest&) = default;
};

/// The limits for new requests.
struct RequestLimits {
    s64 songs{1};             ///< The number of songs that one guest can request in the time below. 0 for no limit.
    s64 window_ms{900'000};   ///< The time for songs. The default is 15 minutes.
    s64 again_ms{7'200'000};  ///< A song that played or that was declined can come back after this time: 2 hours.

    /// Connects the limits to the settings of a program. The prefix is, for example, "requests".
    void bind(SettingsMap& map, std::string_view prefix);
};

/// The answer to a guest.
enum class RequestAnswer : u8 {
    added,            ///< The request is in the list.
    voted,            ///< A different guest has the song in the list. The request is a vote for it.
    already,          ///< This guest has the song in the list, or voted for it.
    closed,           ///< The list does not take requests now.
    too_many,         ///< The guest must wait before the next request.
    played_recently,  ///< The song played less than RequestLimits::again_ms ago.
    declined,         ///< The song was declined less than RequestLimits::again_ms ago.
};

/// The answer to a guest, with its data.
struct RequestReply {
    RequestAnswer answer{RequestAnswer::added};  ///< The answer.
    RequestId id{0};                             ///< The request in the list, for added, voted and already. Or 0.
    s64 wait_ms{0};  ///< When the guest can try again, for too_many, played_recently and declined. Or 0.
};

/// The song requests of one list.
///
/// Each change records one change of the entity "requests" with the ID of the list (list_id()). A program that reads
/// such a change reads the requests again. For one thread at a time.
class RequestStore : public db::ChangeTracked {
public:
    /// Uses a connection that is already open, for example from db::open_profile(). Makes the tables and the list when
    /// they are missing.
    /// @param connection  The connection.
    /// @param list        The name of the list, with the rules of is_valid_app(). For example apps::floor.
    /// @param origin      The name of the program in the change log.
    [[nodiscard]] static Result<std::unique_ptr<RequestStore>> open(std::unique_ptr<db::Connection> connection,
                                                                    std::string_view list,
                                                                    std::string_view origin = {});

    /// Opens or makes the tables and the list in a database.
    [[nodiscard]] static Result<std::unique_ptr<RequestStore>> open(const db::Config& config, std::string_view list,
                                                                    std::string_view origin = {});

    /// Gives the ID of the list, which the change log has.
    [[nodiscard]] s64 list_id() const noexcept { return list_; }

    // The list

    /// Tells if the list takes requests and votes. A new list does.
    [[nodiscard]] Result<bool> takes_requests();

    /// Starts or stops the requests and the votes, for example when the DJ pauses them.
    [[nodiscard]] Result<void> set_takes_requests(bool takes);

    // Guests

    /// Adds the request of a guest when the limits permit it. The function uses the track, the title, the artist, the
    /// guest, the name, the note and at_ms. Two guests that request the same song at the same time make one request
    /// with two votes.
    /// @param request  The request. An empty title or guest, or a text that is too long, gives invalid_argument.
    /// @param limits   The limits. A vote does not count for RequestLimits::songs.
    [[nodiscard]] Result<RequestReply> request(const SongRequest& request, const RequestLimits& limits);

    /// Adds the vote of a guest to an open request. Gives false when the guest voted for it already.
    /// Gives ErrorCode::conflict when the request is not open, or when the list takes no votes.
    [[nodiscard]] Result<bool> vote(RequestId id, std::string_view guest);

    /// Removes the vote of a guest. Gives false when there is none. The request stays, also with no votes.
    [[nodiscard]] Result<bool> take_back_vote(RequestId id, std::string_view guest);

    /// Gives the open requests that have a vote of the guest.
    [[nodiscard]] Result<std::vector<RequestId>> votes_of(std::string_view guest);

    // The program

    /// Gives the open requests. The one with the most votes is first, then the oldest one.
    [[nodiscard]] Result<std::vector<SongRequest>> open_requests();

    /// Gives all the requests from a time, the oldest first. For example for the report of a night.
    [[nodiscard]] Result<std::vector<SongRequest>> requests_since(s64 at_ms);

    /// Gives one request.
    [[nodiscard]] Result<SongRequest> find(RequestId id);

    /// Changes the state of a request. Gives ErrorCode::conflict when can_change() does not permit it.
    [[nodiscard]] Result<void> set_state(RequestId id, RequestState state, s64 now_ms);

    /// Tells the list that a track started. Its open request becomes played. Gives false when there is none.
    [[nodiscard]] Result<bool> track_played(TrackId track, s64 now_ms);

    // Personal data

    /// Removes the requests from before a time, with their votes. Gives the number of removed requests. The names and
    /// the notes are personal data: call it after each night.
    [[nodiscard]] Result<s64> remove_before(s64 at_ms);

    /// Removes the requests and the votes of a guest, for example when a person blocks the phone. A request goes also
    /// when other guests voted for it. Gives the number of removed requests.
    [[nodiscard]] Result<s64> remove_guest(std::string_view guest);

private:
    /// Takes the open connection, its change log and the ID of the list. Use open().
    RequestStore(Opened opened, s64 list);

    /// Gives the ID of a list, and makes the list when it is missing.
    [[nodiscard]] static Result<s64> find_list(db::Connection& connection, std::string_view name);

    /// Locks the list, runs the change and records it, in one transaction. Thus the checks of two programs do not mix.
    /// @param change  Gives true when it wrote something. An error, or false, rolls all back.
    /// @return The result of the change.
    [[nodiscard]] Result<bool> edit(const std::function<Result<bool>()>& change);

    /// Gives the newest request of the same song. When there is none, the ID is 0.
    [[nodiscard]] Result<SongRequest> newest_of(const SongRequest& song);

    /// Gives how long the guest must wait before a new request, or 0. The list must be locked.
    [[nodiscard]] Result<s64> wait_of(const SongRequest& request, const RequestLimits& limits);

    /// Writes a new request with its first vote. The list must be locked.
    [[nodiscard]] Result<RequestId> insert(const SongRequest& request);

    /// Adds a vote. Gives false when there is one already. The list must be locked.
    [[nodiscard]] Result<bool> add_vote(RequestId id, std::string_view guest);

    /// Writes a state and gives true. The list must be locked.
    [[nodiscard]] Result<bool> write_state(RequestId id, RequestState state, s64 now_ms);

    s64 list_;
};

}  // namespace dc::library

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The AcoustID web service (version 2): find a song by its Chromaprint fingerprint, and connect the
/// account of the user. See docs/specs/removable-drives.md section 4.3.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/http.hpp>

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net {

/// The settings of an AcoustID client.
struct AcoustIdOptions {
    /// The application key. The developer registers the program at acoustid.org and ships the key
    /// with the program. Every request needs it.
    std::string app_key;
    /// The user key: the key of the person who uses the program. A lookup needs it from 2027-01-01.
    /// Get it with request_link() and link_status(), or let the user paste it. Never ship one.
    std::string user_key;
    std::string user_agent;                               ///< The User-Agent header.
    std::string base_url{"https://api.acoustid.org/v2"};  ///< The web service root, without "/" at the end.
    /// The shortest time between requests. AcoustID permits about 3 per second for each user.
    std::chrono::milliseconds interval{334};
    RetryPolicy retry{};  ///< The retry settings. A status of 429 gets a longer wait each time.
};

/// A MusicBrainz recording of an AcoustID lookup.
struct AcoustIdRecording {
    std::string id;                           ///< The MusicBrainz recording ID.
    std::string title;                        ///< The title, or empty when MusicBrainz has none.
    std::string artist;                       ///< The artists, with ", " between them.
    s32 duration_s{0};                        ///< The length in seconds, or 0.
    std::vector<std::string> release_groups;  ///< The titles of the albums and singles with the recording.
};

/// A result of an AcoustID lookup: one AcoustID track and its recordings.
struct AcoustIdResult {
    std::string id;                             ///< The AcoustID (a UUID).
    f64 score{0.0};                             ///< How well the fingerprint agrees, 0 to 1.
    std::vector<AcoustIdRecording> recordings;  ///< The recordings, in the order of AcoustID.
};

/// A request to connect the account of a user, from request_link().
struct AcoustIdLink {
    std::string user_key;  ///< The new user key. It works after the user approves.
    std::string code;      ///< The short code that the user types at acoustid.org/link, for example "WT14-9E3S".
    std::string url;       ///< The address that opens the approval page with the code.
    std::string expires;   ///< When the code stops working (ISO 8601).
};

/// The state of a user key.
enum class AcoustIdKeyState {
    pending,   ///< Waiting for the user. Ask again in a few seconds, until the code expires.
    approved,  ///< The key works.
    declined,  ///< The user declined. Ask the user before a new request.
    expired,   ///< The code was not used in time, or the key was not used for a year. Request a new link.
    revoked,   ///< The user disconnected the program. Ask the user before a new request.
    unknown,   ///< No such key. Request a new link.
};

/// Gives the name of a key state, for example "approved".
[[nodiscard]] std::string_view to_string(AcoustIdKeyState state) noexcept;

/// The state of a user key, from link_status().
struct AcoustIdKeyStatus {
    AcoustIdKeyState state{AcoustIdKeyState::unknown};  ///< The state.
    std::string expires;                                ///< When a pending code stops working, or empty.
};

/// The error codes of the AcoustID service that a program must handle.
inline constexpr s32 acoustid_error_invalid_app_key = 4;     ///< The application key is wrong.
inline constexpr s32 acoustid_error_invalid_user_key = 6;    ///< The user key is wrong or not approved yet.
inline constexpr s32 acoustid_error_too_many_requests = 14;  ///< The rate limit refused the request.
inline constexpr s32 acoustid_error_user_key_required = 21;  ///< The lookup needs a user key.

/// The website of AcoustID, for the credit line and the logo link.
inline constexpr std::string_view acoustid_website = "https://acoustid.org";

/// The page where a user types the code of request_link().
inline constexpr std::string_view acoustid_link_page = "https://acoustid.org/link";

/// The page where a user sees and disconnects the programs that use the account.
inline constexpr std::string_view acoustid_apps_page = "https://acoustid.org/my-keys";

/// The credit line that a program shows next to names from AcoustID.
inline constexpr std::string_view acoustid_credit = "Song identification by AcoustID (acoustid.org)";

/// Gives the application key of this build: the value of the environment variable
/// DECKCAST_ACOUSTID_API_KEY when CMake configured the build, or an empty text.
[[nodiscard]] std::string_view program_acoustid_key() noexcept;

/// Gives the application key to use: the key of a setting when it is not empty, otherwise the key
/// of the build.
[[nodiscard]] std::string acoustid_app_key(std::string_view setting);

/// Tells if an error of AcoustIdClient means that the user must connect the account (again): no
/// user key, a wrong user key, or a key that is not approved. The program then shows "Connect".
[[nodiscard]] bool acoustid_needs_user(const Error& error) noexcept;

/// Finds songs by their fingerprints at the AcoustID web service. It obeys the rate limit: one
/// client sends at most one request per interval. Thread-safe when the HttpClient is thread-safe.
class AcoustIdClient {
public:
    /// Makes a client that sends its requests through an HTTP client. The HTTP client must stay alive.
    AcoustIdClient(HttpClient& http, AcoustIdOptions options);

    /// Finds the tracks of a fingerprint in the compressed text form (dc::analysis::acoustid_text())
    /// and the length of the whole file in seconds. The results come best first, with the MusicBrainz
    /// recordings and their albums. No match gives an empty list. A service error gives:
    /// unsupported when the user must connect (acoustid_needs_user()), conflict for the rate limit,
    /// invalid_argument for a wrong request, and io for the other errors.
    [[nodiscard]] Result<std::vector<AcoustIdResult>> lookup(std::string_view fingerprint, s32 duration_s);

    /// Asks for a new user key and a code that the user approves at acoustid.org/link. The device
    /// name (for example the computer name) is shown to the user. Then call link_status() every few
    /// seconds until the state is not pending.
    [[nodiscard]] Result<AcoustIdLink> request_link(std::string_view device);

    /// Gives the state of a user key.
    [[nodiscard]] Result<AcoustIdKeyStatus> link_status(std::string_view user_key);

    /// Replaces the user key, for example after the user approved a link. Do not call it while
    /// another thread uses the client.
    void set_user_key(std::string user_key);

private:
    /// Sends a POST request with form fields, the application key and a user key (when not empty).
    [[nodiscard]] Result<HttpResponse> post(std::string_view method, const Fields& fields, std::string_view user_key);

    HttpClient& http_;
    AcoustIdOptions options_;
    RateLimiter limiter_;
};

/// Reads the response of a lookup. It fails with parse for text that is not a JSON object, and with
/// the error of the service for a response with status "error".
[[nodiscard]] Result<std::vector<AcoustIdResult>> parse_acoustid_lookup(std::string_view json);

}  // namespace dc::net

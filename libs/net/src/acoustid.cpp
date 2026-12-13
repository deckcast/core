// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/acoustid.hpp>

#include "service.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace dc::net {

namespace {

using nlohmann::json;

/// The start of the message of an error that needs the user to connect the account.
constexpr std::string_view needs_user_text = "AcoustID needs the account of the user";

/// The states and their names.
constexpr std::array<std::pair<AcoustIdKeyState, std::string_view>, 6> state_names{{
    {AcoustIdKeyState::pending, "pending"},
    {AcoustIdKeyState::approved, "approved"},
    {AcoustIdKeyState::declined, "declined"},
    {AcoustIdKeyState::expired, "expired"},
    {AcoustIdKeyState::revoked, "revoked"},
    {AcoustIdKeyState::unknown, "unknown"},
}};

/// Turns a response with status "error" into an Error.
Error service_error(const json& root) {
    const auto& error = detail::member(root, "error");
    const auto code = static_cast<s32>(detail::integer(error, "code", 0));
    const std::string message = detail::text(error, "message");
    const std::string suffix = " (AcoustID error " + std::to_string(code) + ": " + message + ")";
    switch (code) {
        case acoustid_error_invalid_user_key:
        case acoustid_error_user_key_required:
            return fail(ErrorCode::unsupported, std::string(needs_user_text) + suffix);
        case acoustid_error_invalid_app_key:
            return fail(ErrorCode::internal, "The application key of AcoustID is wrong" + suffix);
        case acoustid_error_too_many_requests:
            return fail(ErrorCode::conflict, "AcoustID refused the request for its rate limit" + suffix);
        case 1:  // Unknown format.
        case 2:  // Missing parameter.
        case 3:  // Invalid fingerprint.
            return fail(ErrorCode::invalid_argument, "AcoustID refused the request" + suffix);
        default: return fail(ErrorCode::io, "AcoustID failed" + suffix);
    }
}

/// Reads the JSON of a response. A body with status "error" gives the error of the service, also for
/// an HTTP status of 400 or more. Other bodies use the status check of the services.
Result<json> read_response(const Result<HttpResponse>& response) {
    if (!response) {
        return response.error();
    }
    json root = json::parse(response.value().body, nullptr, false);
    if (!root.is_discarded() && root.is_object()) {
        const std::string status = detail::text(root, "status");
        if (status == "error") {
            return service_error(root);
        }
        if (status == "ok" && response.value().status < 300) {
            return root;
        }
    }
    if (auto checked = detail::check_status(response.value(), "AcoustID"); !checked) {
        return checked.error();
    }
    return fail(ErrorCode::parse, "AcoustID gave a response that is not a JSON object with a status");
}

/// Reads the results of a lookup from the root object.
std::vector<AcoustIdResult> read_results(const json& root) {
    std::vector<AcoustIdResult> results;
    const auto& list = detail::member(root, "results");
    if (!list.is_array()) {
        return results;
    }
    for (const auto& item : list) {
        AcoustIdResult result;
        result.id = detail::text(item, "id");
        const auto& score = detail::member(item, "score");
        result.score = score.is_number() ? score.get<f64>() : 0.0;
        const auto& recordings = detail::member(item, "recordings");
        if (recordings.is_array()) {
            for (const auto& r : recordings) {
                AcoustIdRecording recording;
                recording.id = detail::text(r, "id");
                recording.title = detail::text(r, "title");
                recording.duration_s = static_cast<s32>(detail::integer(r, "duration", 0));
                const auto& artists = detail::member(r, "artists");
                if (artists.is_array()) {
                    for (const auto& a : artists) {
                        const auto name = detail::text(a, "name");
                        if (!name.empty()) {
                            recording.artist += (recording.artist.empty() ? "" : ", ") + name;
                        }
                    }
                }
                const auto& groups = detail::member(r, "releasegroups");
                if (groups.is_array()) {
                    for (const auto& g : groups) {
                        const auto title = detail::text(g, "title");
                        if (!title.empty()) {
                            recording.release_groups.push_back(title);
                        }
                    }
                }
                if (!recording.id.empty()) {
                    result.recordings.push_back(std::move(recording));
                }
            }
        }
        if (!result.id.empty()) {
            results.push_back(std::move(result));
        }
    }
    std::stable_sort(results.begin(), results.end(),
                     [](const AcoustIdResult& a, const AcoustIdResult& b) { return a.score > b.score; });
    return results;
}

}  // namespace

/// Gives the name of a key state.
std::string_view to_string(AcoustIdKeyState state) noexcept {
    for (const auto& [value, name] : state_names) {
        if (value == state) {
            return name;
        }
    }
    return "unknown";
}

/// Gives the application key to use.
std::string acoustid_app_key(std::string_view setting) {
    return std::string(setting.empty() ? program_acoustid_key() : setting);
}

/// Tells if an error needs the user to connect the account.
bool acoustid_needs_user(const Error& error) noexcept {
    return error.code == ErrorCode::unsupported && std::string_view(error.message).starts_with(needs_user_text);
}

/// Makes the client.
AcoustIdClient::AcoustIdClient(HttpClient& http, AcoustIdOptions options)
    : http_(http), options_(std::move(options)), limiter_(options_.interval) {}

/// Replaces the user key.
void AcoustIdClient::set_user_key(std::string user_key) {
    options_.user_key = std::move(user_key);
}

/// Sends a POST request with form fields.
Result<HttpResponse> AcoustIdClient::post(std::string_view method, const Fields& fields, std::string_view user_key) {
    if (options_.app_key.empty()) {
        return fail(ErrorCode::invalid_argument, "The AcoustID client has no application key");
    }
    HttpRequest request;
    request.method = "POST";
    request.url = options_.base_url + "/" + std::string(method);
    request.headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    request.headers.emplace_back("Accept", "application/json");
    // Keys go in headers, not in the URL, so that they are not in server and proxy logs.
    request.headers.emplace_back("Acoustid-App-Key", options_.app_key);
    if (!user_key.empty()) {
        request.headers.emplace_back("Acoustid-User-Key", std::string(user_key));
    }
    if (!options_.user_agent.empty()) {
        request.headers.emplace_back("User-Agent", options_.user_agent);
    }
    Fields all{{"format", "json"}};
    all.insert(all.end(), fields.begin(), fields.end());
    request.body = query_string(all).substr(1);  // Without the "?".
    return send_with_retry(http_, request, limiter_, options_.retry);
}

/// Finds the tracks of a fingerprint.
Result<std::vector<AcoustIdResult>> AcoustIdClient::lookup(std::string_view fingerprint, s32 duration_s) {
    if (fingerprint.empty() || duration_s <= 0) {
        return fail(ErrorCode::invalid_argument, "An AcoustID lookup needs a fingerprint and a length");
    }
    const Fields fields{{"meta", "recordings releasegroups compress"},
                        {"duration", std::to_string(duration_s)},
                        {"fingerprint", std::string(fingerprint)}};
    auto root = read_response(post("lookup", fields, options_.user_key));
    if (!root) {
        return root.error();
    }
    return read_results(root.value());
}

/// Asks for a new user key and a code.
Result<AcoustIdLink> AcoustIdClient::request_link(std::string_view device) {
    Fields fields;
    if (!device.empty()) {
        fields.emplace_back("device", std::string(device.substr(0, 100)));
    }
    auto root = read_response(post("user/request_link", fields, {}));
    if (!root) {
        return root.error();
    }
    const auto& user = detail::member(root.value(), "user");
    const auto& link = detail::member(user, "link");
    AcoustIdLink result;
    result.user_key = detail::text(user, "apikey");
    result.code = detail::text(link, "code");
    result.url = detail::text(link, "url");
    result.expires = detail::text(link, "expires");
    if (result.user_key.empty() || result.code.empty()) {
        return fail(ErrorCode::parse, "AcoustID gave a link with no key or no code");
    }
    return result;
}

/// Gives the state of a user key.
Result<AcoustIdKeyStatus> AcoustIdClient::link_status(std::string_view user_key) {
    if (user_key.empty()) {
        return fail(ErrorCode::invalid_argument, "The link status needs a user key");
    }
    auto root = read_response(post("user/link_status", {}, user_key));
    if (!root) {
        return root.error();
    }
    const auto& key = detail::member(root.value(), "key");
    AcoustIdKeyStatus status;
    const auto state = detail::text(key, "state");
    for (const auto& [value, name] : state_names) {
        if (name == state) {
            status.state = value;
        }
    }
    status.expires = detail::text(key, "expires");
    return status;
}

/// Reads the response of a lookup.
Result<std::vector<AcoustIdResult>> parse_acoustid_lookup(std::string_view text) {
    HttpResponse response;
    response.status = 200;
    response.body = std::string(text);
    auto root = read_response(response);
    if (!root) {
        return root.error();
    }
    return read_results(root.value());
}

}  // namespace dc::net

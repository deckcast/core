// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/api_error.hpp>

#include <nlohmann/json.hpp>

#include <utility>

namespace dc::client {

namespace {

using Json = nlohmann::json;

/// All the codes, to find a code by its name.
constexpr ErrorCode all_codes[] = {
    ErrorCode::invalid_argument, ErrorCode::not_found, ErrorCode::io,      ErrorCode::parse,
    ErrorCode::unsupported,      ErrorCode::conflict,  ErrorCode::internal};

/// Gives the code for a status, for a body that does not name a code of core.
ErrorCode code_of(int status) noexcept {
    switch (status) {
        case 400:
        case 413:
        case 416: return ErrorCode::invalid_argument;
        case 404: return ErrorCode::not_found;
        case 401:
        case 403:
        case 405:
        case 501: return ErrorCode::unsupported;
        case 409:
        case 429:
        case 503: return ErrorCode::conflict;
        default: return ErrorCode::io;
    }
}

/// Gives a string member of an object, or an empty text.
std::string text_of(const Json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

/// Maps the codes of core.
int http_status(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::invalid_argument:
        case ErrorCode::parse: return 400;
        case ErrorCode::not_found: return 404;
        case ErrorCode::conflict: return 409;
        case ErrorCode::unsupported: return 501;
        case ErrorCode::io:
        case ErrorCode::internal: break;
    }
    return 500;
}

/// The names are a part of the API, so they do not follow the texts of dc::to_string().
std::string_view api_code(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::invalid_argument: return "invalid_argument";
        case ErrorCode::not_found: return "not_found";
        case ErrorCode::io: return "io";
        case ErrorCode::parse: return "parse";
        case ErrorCode::unsupported: return "unsupported";
        case ErrorCode::conflict: return "conflict";
        case ErrorCode::internal: break;
    }
    return "internal";
}

/// Writes the object.
std::string error_body(std::string_view code, std::string_view message) {
    return Json{{"code", code}, {"message", message}}.dump(-1, ' ', false, Json::error_handler_t::replace);
}

/// Prefers the code of the body to the status, because the status has less detail.
Error read_error(int status, std::string_view body) {
    Error error{code_of(status), "The server answered with status " + std::to_string(status) + "."};
    const Json json = Json::parse(body, nullptr, false);
    if (!json.is_object()) {
        return error;
    }
    const std::string name = text_of(json, "code");
    for (const ErrorCode code : all_codes) {
        if (api_code(code) == name) {
            error.code = code;
        }
    }
    if (std::string message = text_of(json, "message"); !message.empty()) {
        error.message = std::move(message);
    }
    return error;
}

}  // namespace dc::client

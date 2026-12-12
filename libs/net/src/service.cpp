// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>

#include "service.hpp"

namespace dc::net::detail {

/// Gives the member of a JSON object, or null.
const nlohmann::json& member(const nlohmann::json& object, std::string_view key) {
    static const nlohmann::json null_value;
    if (!object.is_object()) {
        return null_value;
    }
    const auto it = object.find(key);
    return it == object.end() ? null_value : *it;
}

/// Gives a string member, or an empty string.
std::string text(const nlohmann::json& object, std::string_view key) {
    const auto& value = member(object, key);
    return value.is_string() ? value.get<std::string>() : std::string{};
}

/// Gives an integer member, or a fallback.
s64 integer(const nlohmann::json& object, std::string_view key, s64 fallback) {
    const auto& value = member(object, key);
    if (value.is_number_integer()) {
        return value.get<s64>();
    }
    if (value.is_number_float()) {
        return static_cast<s64>(value.get<f64>());
    }
    return fallback;
}

/// Gives a string or a number member as text.
std::string id_text(const nlohmann::json& object, std::string_view key) {
    const auto& value = member(object, key);
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_number_integer()) {
        return std::to_string(value.get<s64>());
    }
    return {};
}

/// Turns the status of a response into an error.
Result<void> check_status(const HttpResponse& response, std::string_view service) {
    const int status = response.status;
    if (status >= 200 && status < 300) {
        return {};
    }
    const std::string what = std::string(service) + " gave HTTP status " + std::to_string(status);
    if (status == 404) {
        return fail(ErrorCode::not_found, what + " (not found)");
    }
    if (status == 400) {
        return fail(ErrorCode::invalid_argument, what + " (bad request)");
    }
    if (status == 401 || status == 403) {
        return fail(ErrorCode::unsupported, what + " (access refused)");
    }
    if (status == 429 || status == 503) {
        return fail(ErrorCode::conflict, what + " (rate limit or busy)");
    }
    return fail(ErrorCode::io, what);
}

/// Turns a response into JSON.
Result<nlohmann::json> json_response(Result<HttpResponse> response, std::string_view service) {
    if (!response.ok()) {
        return response.error();
    }
    if (auto status = check_status(response.value(), service); !status.ok()) {
        return status.error();
    }
    auto json = nlohmann::json::parse(response.value().body, nullptr, false);
    if (json.is_discarded()) {
        return fail(ErrorCode::parse, std::string(service) + " gave a response that is not JSON");
    }
    return json;
}

}  // namespace dc::net::detail

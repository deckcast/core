// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shared parts of the metadata service clients: safe JSON reads and status checks.

#include <deckcast/net/http.hpp>

#include <deckcast/base/types.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace dc::net::detail {

/// Gives the member of a JSON object, or null when the value is not an object or has no such member.
[[nodiscard]] const nlohmann::json& member(const nlohmann::json& object, std::string_view key);

/// Gives a string member, or an empty string when it is missing or not a string.
[[nodiscard]] std::string text(const nlohmann::json& object, std::string_view key);

/// Gives an integer member, or a fallback when it is missing or not a number.
[[nodiscard]] s64 integer(const nlohmann::json& object, std::string_view key, s64 fallback = 0);

/// Gives a string or a number member as text, for example an ID that a service gives as a number.
[[nodiscard]] std::string id_text(const nlohmann::json& object, std::string_view key);

/// Turns a response into JSON. It fails with not_found for status 404, with invalid_argument for 400,
/// with unsupported for 401 and 403, with io for other statuses of 300 or more, and with parse for a
/// body that is not JSON.
[[nodiscard]] Result<nlohmann::json> json_response(Result<HttpResponse> response, std::string_view service);

/// Gives success for a status of 200 to 299. Otherwise it gives the error that json_response() describes;
/// status 429 and 503 give conflict.
[[nodiscard]] Result<void> check_status(const HttpResponse& response, std::string_view service);

}  // namespace dc::net::detail

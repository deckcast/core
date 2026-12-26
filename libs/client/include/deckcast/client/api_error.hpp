// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The errors of the HTTP APIs of the DeckCast servers. A server writes an error as a status and the JSON object
/// {"code": "not_found", "message": "..."}, and a client reads it back.

#include <deckcast/base/result.hpp>

#include <string>
#include <string_view>

namespace dc::client {

/// Gives the HTTP status of an error code: 400, 404, 409, 501 or 500.
[[nodiscard]] int http_status(ErrorCode code) noexcept;

/// Gives the name of an error code in the APIs, for example "not_found".
[[nodiscard]] std::string_view api_code(ErrorCode code) noexcept;

/// Gives the JSON body of an error. A text that is not UTF-8 gets replacement characters.
[[nodiscard]] std::string error_body(std::string_view code, std::string_view message);

/// Makes an error from the response of a server. It uses the code and the message of the body. A body in a different
/// form, for example from a proxy, gives an error from the status only.
[[nodiscard]] Error read_error(int status, std::string_view body);

}  // namespace dc::client

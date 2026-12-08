// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/result.hpp>

namespace dc {

/// Gives the English name of an error code, for logs.
const char* to_string(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::invalid_argument: return "invalid argument";
        case ErrorCode::not_found: return "not found";
        case ErrorCode::io: return "input/output error";
        case ErrorCode::parse: return "parse error";
        case ErrorCode::unsupported: return "unsupported";
        case ErrorCode::conflict: return "conflict";
        case ErrorCode::internal: return "internal error";
    }
    return "unknown error";
}

}  // namespace dc

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The fields of a CSV file (RFC 4180). All the libraries that write CSV files use it.

#include <string>
#include <string_view>

namespace dc {

/// Gives the text of a field. A field that has the separator, a quote, a line end, or a space at one of its ends gets
/// quotes around it.
[[nodiscard]] std::string csv_field(std::string_view text, char separator = ',');

}  // namespace dc

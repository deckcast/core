// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small thread-safe log. Do not call it from the audio thread:
/// it locks a mutex and can allocate memory.

#include <functional>
#include <string_view>

namespace dc::log {

/// Log levels, from most detail to least.
enum class Level { trace, debug, info, warning, error, off };

/// A function that receives each log line that passes the level filter.
using Sink = std::function<void(Level, std::string_view)>;

/// Gives the English name of a level, for example "warning".
[[nodiscard]] const char* to_string(Level level) noexcept;

/// Sets the lowest level that the log sends to the sink. The default is info.
void set_level(Level level) noexcept;

/// Gives the lowest level that the log sends to the sink.
[[nodiscard]] Level level() noexcept;

/// Sets the function that receives log lines.
/// An empty function sends the lines to standard error again.
void set_sink(Sink sink);

/// Sends one line to the sink when its level passes the filter.
void write(Level level, std::string_view message);

/// Sends one debug line.
inline void debug(std::string_view message) {
    write(Level::debug, message);
}

/// Sends one information line.
inline void info(std::string_view message) {
    write(Level::info, message);
}

/// Sends one warning line.
inline void warning(std::string_view message) {
    write(Level::warning, message);
}

/// Sends one error line.
inline void error(std::string_view message) {
    write(Level::error, message);
}

}  // namespace dc::log

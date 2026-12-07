// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/log.hpp>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <utility>

namespace dc::log {
namespace {

std::atomic<Level> g_level{Level::info};
std::mutex g_mutex;
Sink g_sink;

/// Writes one line to standard error. This is the sink when no other sink is set.
void write_stderr(Level level, std::string_view message) {
    std::fprintf(stderr, "[%s] %.*s\n", to_string(level), static_cast<int>(message.size()), message.data());
}

}  // namespace

/// Gives the English name of a level, for example "warning".
const char* to_string(Level level) noexcept {
    switch (level) {
        case Level::trace: return "trace";
        case Level::debug: return "debug";
        case Level::info: return "info";
        case Level::warning: return "warning";
        case Level::error: return "error";
        case Level::off: return "off";
    }
    return "unknown";
}

/// Sets the lowest level that the log sends to the sink.
void set_level(Level new_level) noexcept {
    g_level.store(new_level, std::memory_order_relaxed);
}

/// Gives the lowest level that the log sends to the sink.
Level level() noexcept {
    return g_level.load(std::memory_order_relaxed);
}

/// Sets the function that receives log lines.
void set_sink(Sink sink) {
    const std::lock_guard lock(g_mutex);
    g_sink = std::move(sink);
}

/// Sends one line to the sink when its level passes the filter.
void write(Level line_level, std::string_view message) {
    if (line_level == Level::off || line_level < level()) {
        return;
    }
    const std::lock_guard lock(g_mutex);
    if (g_sink) {
        g_sink(line_level, message);
    } else {
        write_stderr(line_level, message);
    }
}

}  // namespace dc::log

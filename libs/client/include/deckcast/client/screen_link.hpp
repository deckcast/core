// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The complete connection of a screen: it finds a program, shows a code, remembers the program, and gets the layouts.
/// See docs/modules/client.md.

#include <deckcast/base/types.hpp>
#include <deckcast/client/live_link.hpp>
#include <deckcast/client/pairing.hpp>
#include <deckcast/client/screen_message.hpp>
#include <deckcast/net/local_service.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace dc::client {

/// The settings of a screen.
struct ScreenLinkSettings {
    std::filesystem::path memory;                   ///< The file with the ID of the screen, its program and its token.
    std::string name{"Screen"};                     ///< The name before the pairing.
    std::string address;                            ///< The address of the program when the network blocks the search.
    std::chrono::milliseconds search_time{1500};    ///< How long one search waits for answers.
    std::chrono::milliseconds search_every{10000};  ///< The time between two searches.
    std::chrono::milliseconds lost_after{5000};     ///< Searches for a lost program after this time.
    RetryWaits waits{std::chrono::milliseconds(500), std::chrono::milliseconds(5000)};  ///< The waits of the link.
    net::LocalNetwork network;                                                          ///< Where to search.
};

/// What the screen does. Threads of the link call these functions, one at a time for one connection. They must not
/// call ScreenLink::stop(). Each one can be empty.
struct ScreenLinkEvents {
    /// The screen has no program. Show the code. A new code replaces it after 5 minutes.
    std::function<void(const std::string& code)> on_code{};
    /// The screen has a program: from its memory, after a pairing, or with a new address. The code is not in use now.
    std::function<void(const PairedServer& program)> on_program{};
    /// The program sent a picture.
    std::function<void(ScreenLayout layout)> on_layout{};
    /// The song started, stopped or jumped. ScreenLink::clock() has its time.
    std::function<void(const SongTime& song)> on_song{};
    /// The connection to the program came up or went down.
    std::function<void(LinkState state, const std::string& why)> on_state{};
};

/// Keeps a screen connected to one program.
///
/// With no program it offers its code to each program that it finds, until a person types the code in one of them. A
/// program that is lost stays the program of the screen: the link connects again, and it searches for the key of the
/// program, which can have a new address. A program that removed the screen ends the pairing, and a new code comes.
class ScreenLink {
public:
    /// Keeps the settings. start() begins the work.
    ScreenLink(ScreenLinkSettings settings, ScreenLinkEvents events);

    /// Ends the connection.
    ~ScreenLink();

    ScreenLink(const ScreenLink&) = delete;
    ScreenLink& operator=(const ScreenLink&) = delete;

    /// Starts the thread. Call it one time.
    void start();

    /// Ends the connection and waits for the threads, a few seconds at most.
    void stop();

    /// Sends the state of the screen, now and after each new connection.
    void report(const ScreenState& state);

    /// Gives the program, or no value before the pairing.
    [[nodiscard]] std::optional<PairedServer> program() const;

    /// Gives the time of the program in nanoseconds, for SongTime::position_at(). It continues while the program is
    /// away.
    [[nodiscard]] s64 clock() const;

private:
    /// What the file keeps.
    struct Memory {
        std::string device;
        std::optional<PairedServer> program;
    };

    /// Reads the file. A file that is not there or not correct gives a new ID.
    [[nodiscard]] Memory read_memory() const;

    /// Writes the file. A failure goes to the log only, because the screen can work without its memory.
    void write_memory(const Memory& memory) const;

    /// Pairs, works, and pairs again, until stop().
    void run();

    /// Offers the code to the programs. Gives no value after stop().
    [[nodiscard]] std::optional<PairedServer> pair(const std::string& device);

    /// Works with a program until it removes the screen or until stop().
    void work(Memory& memory);

    /// Keeps the program and tells the screen.
    void use_program(const PairedServer& program);

    /// Reads a message of the program.
    void use_message(std::string_view message) const;

    /// Keeps the state of the link and wakes the thread.
    void use_state(LinkState state, const std::string& why);

    ScreenLinkSettings settings_;
    ScreenLinkEvents events_;
    std::atomic<bool> stopping_{false};
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<PairedServer> program_;
    std::shared_ptr<LiveLink> link_;
    std::string report_;  ///< The last state of the screen.
    LinkState state_{LinkState::off};
    bool refused_{false};                               ///< The program does not know the token.
    std::chrono::steady_clock::time_point lost_since_;  ///< When the link went down.
    std::thread thread_;
};

}  // namespace dc::client

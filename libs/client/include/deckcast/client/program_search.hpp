// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The programs that screens can find on the local network, for example Floor and Vox.

#include <deckcast/base/types.hpp>
#include <deckcast/net/local_service.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace dc::client {

/// The type of the service that each program with screens announces.
inline constexpr std::string_view program_service_type = "_deckcast._tcp";

/// A program that announces itself. Its key makes it the same program after a change of its address.
struct ProgramInfo {
    std::string name;        ///< The name for people, for example "Vox on BAR-PC".
    std::string product;     ///< The product, for example "vox".
    std::string server_key;  ///< The fingerprint of its key.
    std::string url;         ///< The address, for example "https://192.168.1.20:8650". Only a search sets it.
};

/// Makes the service that net::LocalAnnouncer announces for a program.
[[nodiscard]] net::LocalService to_service(const ProgramInfo& program, u16 port);

/// Searches for programs. It takes the complete time, or ends when stop becomes true. A false program can announce any
/// name and any key, so the pairing and the encrypted connection must prove the key.
[[nodiscard]] std::vector<ProgramInfo> find_programs(std::chrono::milliseconds time = std::chrono::milliseconds(1500),
                                                     const std::atomic<bool>* stop = nullptr,
                                                     const net::LocalNetwork& network = {});

}  // namespace dc::client

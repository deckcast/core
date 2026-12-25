// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The pairing of a screen with a program. The screen shows a code, a person types it in the program, and each side
/// proves that it knows the code. The code never crosses the network. See docs/modules/client.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace dc::client {

/// Makes a random code with 8 letters and digits, for example "K7QM-3XPD". It has no I, O, 0 and 1, which look alike.
[[nodiscard]] std::string make_pairing_code();

/// Reads a code that a person typed: small letters, spaces and "-" are permitted. Gives the 8 characters, or no value.
[[nodiscard]] std::optional<std::string> read_pairing_code(std::string_view text);

/// The first message of a screen.
struct PairingHello {
    std::string device;  ///< The ID of the screen. It stays the same after a restart.
    std::string name;    ///< The name that the screen has now, for the list in the program.
    std::string nonce;   ///< A random text for one code and one connection.
    std::string proof;   ///< Shows that the screen knows the code, and which key the server has for it.
};

/// The answer of the program.
struct PairingReply {
    std::string name;    ///< The name that the person gave the screen.
    std::string server;  ///< The name of the program.
    std::string token;   ///< The token of the screen.
    std::string proof;   ///< Shows that the program knows the code.
};

/// Writes the messages as JSON.
[[nodiscard]] std::string to_message(const PairingHello& hello);
/// Writes the answer as JSON.
[[nodiscard]] std::string to_message(const PairingReply& reply);

/// Reads the messages. A message that is not complete gives ErrorCode::parse.
[[nodiscard]] Result<PairingHello> read_pairing_hello(std::string_view message);

/// Reads the answer. Gives ErrorCode::parse for a different message.
[[nodiscard]] Result<PairingReply> read_pairing_reply(std::string_view message);

/// The key that both sides make from the code. It is slow to make (scrypt, 32 MiB), so that a computer that recorded a
/// pairing cannot try all the codes before the code ends.
class PairingKey {
public:
    /// Makes the key from the 8 characters of the code and the nonce of the screen.
    [[nodiscard]] static Result<PairingKey> make(std::string_view code, std::string_view nonce);

    /// Gives the proof of the screen. server_key is the fingerprint of the key of the server. A computer between the
    /// two sides has a different key, so its proof is wrong.
    [[nodiscard]] std::string proof(const PairingHello& hello, std::string_view server_key) const;

    /// Gives the proof of the program.
    [[nodiscard]] std::string proof(const PairingReply& reply, std::string_view device,
                                    std::string_view server_key) const;

private:
    /// Keeps the key.
    explicit PairingKey(const std::array<u8, 32>& key) noexcept : key_(key) {}

    std::array<u8, 32> key_;
};

/// Compares two proofs. The time does not tell how much of them is equal.
[[nodiscard]] bool same_proof(std::string_view a, std::string_view b) noexcept;

/// The code that a screen shows now. A new code comes after 5 minutes and after five wrong answers. More than one
/// connection can use it, one for each program that the screen found.
class PairingCode {
public:
    /// Called with each new code, for the display.
    using Show = std::function<void(const std::string& code)>;

    /// Makes the first code when a connection asks for it.
    explicit PairingCode(Show show, std::chrono::milliseconds lifetime = std::chrono::minutes(5));

    /// Gives the code, or makes a new one when the old one ended.
    [[nodiscard]] std::string get();

    /// Counts an answer with a wrong proof.
    void wrong_answer();

private:
    static constexpr int max_wrong = 5;

    Show show_;
    std::chrono::milliseconds lifetime_;
    std::mutex mutex_;
    std::string code_;
    std::chrono::steady_clock::time_point end_;
    int wrong_{0};
};

/// What a screen remembers about its program. LiveSettings takes these values.
struct PairedServer {
    std::string url;         ///< The address of the program.
    std::string server_key;  ///< The fingerprint of its key.
    std::string token;       ///< The token of the screen. Keep it secret.
    std::string name;        ///< The name of the screen.
    std::string server;      ///< The name of the program.
};

/// Offers a screen to a program until a person types the code there. It connects again after each failure. Gives
/// ErrorCode::conflict when stop becomes true, and an error at once for an address that is not correct. The address
/// must start with "https://".
[[nodiscard]] Result<PairedServer> pair_with_server(const std::string& url, const std::string& device,
                                                    const std::string& name, PairingCode& code,
                                                    const std::atomic<bool>& stop);

}  // namespace dc::client

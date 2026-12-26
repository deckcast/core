// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/pairing.hpp>

#include <deckcast/base/block_digest.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/client/reconnecting.hpp>
#include <deckcast/net/websocket.hpp>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "address.hpp"

namespace dc::client {

namespace {

using nlohmann::json;

/// The 32 characters of the codes, so that 5 random bits select one.
constexpr std::string_view alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static_assert(alphabet.size() == 32);

constexpr usize code_length = 8;

/// The cost of the key: 32 MiB of memory.
constexpr u64 scrypt_n = 1U << 15U;
constexpr u64 scrypt_r = 8;
constexpr u64 scrypt_p = 1;
constexpr u64 scrypt_memory = u64{64} << 20U;

/// The longest text in a message of the pairing.
constexpr usize max_text = 1000;

/// The time between two looks at the code and at the stop mark.
constexpr u32 step_ms = 200;

/// Fills bytes with random values. The pairing is not safe without them, so a failure ends it.
void fill_random(std::span<u8> bytes) {
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        throw std::runtime_error("The system gives no random numbers.");
    }
}

/// Joins texts with their lengths, so that two different lists never give the same text.
std::string join(std::initializer_list<std::string_view> texts) {
    std::string out;
    for (const std::string_view text : texts) {
        out += std::to_string(text.size()) + ":";
        out += text;
    }
    return out;
}

/// Reads the texts of a message with a type.
Result<std::vector<std::string>> read_texts(std::string_view message, const char* type,
                                            std::initializer_list<const char*> names) {
    const Error wrong{ErrorCode::parse, "The pairing message is not correct."};
    const json object = json::parse(message, nullptr, false);
    if (!object.is_object() || object.value("type", json()) != type) {
        return wrong;
    }
    std::vector<std::string> out;
    for (const char* name : names) {
        const auto found = object.find(name);
        if (found == object.end() || !found->is_string()) {
            return wrong;
        }
        out.push_back(found->get<std::string>());
        if (out.back().size() > max_text) {
            return wrong;
        }
    }
    return out;
}

/// Waits in short steps. Gives false when stop became true.
bool wait_for(std::chrono::milliseconds time, const std::atomic<bool>& stop) {
    const auto end = std::chrono::steady_clock::now() + time;
    while (!stop && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !stop;
}

/// Works on one connection: offers the code, and checks the answers. Gives no value when the connection ended.
std::optional<PairedServer> offer(net::WebSocket& socket, const std::string& device, const std::string& name,
                                  PairingCode& code, const std::atomic<bool>& stop) {
    const std::string server_key = socket.server_key();
    std::string offered;
    PairingHello hello;
    std::optional<PairingKey> key;
    while (!stop) {
        if (const std::string now = code.get(); now != offered) {
            std::array<u8, 16> nonce{};
            fill_random(nonce);
            hello = {device, name, to_hex(nonce), ""};
            auto made = PairingKey::make(read_pairing_code(now).value_or(""), hello.nonce);
            if (!made) {
                return std::nullopt;
            }
            key = made.value();
            hello.proof = key->proof(hello, server_key);
            if (!socket.send_text(to_message(hello))) {
                return std::nullopt;
            }
            offered = now;
        }
        const auto message = socket.receive(step_ms);
        if (!message) {
            return std::nullopt;
        }
        if (!message.value()) {
            continue;
        }
        const auto reply = read_pairing_reply(*message.value());
        if (reply && same_proof(reply.value().proof, key->proof(reply.value(), device, server_key))) {
            return PairedServer{"", server_key, reply.value().token, reply.value().name, reply.value().server};
        }
        code.wrong_answer();
    }
    return std::nullopt;
}

}  // namespace

/// Uses 5 random bits for each character.
std::string make_pairing_code() {
    std::array<u8, code_length> bytes{};
    fill_random(bytes);
    std::string code;
    for (const u8 byte : bytes) {
        if (code.size() == code_length / 2) {
            code += '-';
        }
        code += alphabet[byte % alphabet.size()];
    }
    return code;
}

/// Removes the separators and checks each character.
std::optional<std::string> read_pairing_code(std::string_view text) {
    std::string code;
    for (const char c : text) {
        if (c == ' ' || c == '-') {
            continue;
        }
        const char upper = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        if (alphabet.find(upper) == std::string_view::npos) {
            return std::nullopt;
        }
        code += upper;
    }
    return code.size() == code_length ? std::optional(code) : std::nullopt;
}

/// Writes the message of the screen.
std::string to_message(const PairingHello& hello) {
    return json{{"type", "hello"},
                {"device", hello.device},
                {"name", hello.name},
                {"nonce", hello.nonce},
                {"proof", hello.proof}}
        .dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Writes the message of the program.
std::string to_message(const PairingReply& reply) {
    return json{{"type", "paired"},
                {"name", reply.name},
                {"server", reply.server},
                {"token", reply.token},
                {"proof", reply.proof}}
        .dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Reads the message of the screen.
Result<PairingHello> read_pairing_hello(std::string_view message) {
    auto texts = read_texts(message, "hello", {"device", "name", "nonce", "proof"});
    if (!texts) {
        return texts.error();
    }
    auto& t = texts.value();
    return PairingHello{std::move(t[0]), std::move(t[1]), std::move(t[2]), std::move(t[3])};
}

/// Reads the message of the program.
Result<PairingReply> read_pairing_reply(std::string_view message) {
    auto texts = read_texts(message, "paired", {"name", "server", "token", "proof"});
    if (!texts) {
        return texts.error();
    }
    auto& t = texts.value();
    return PairingReply{std::move(t[0]), std::move(t[1]), std::move(t[2]), std::move(t[3])};
}

/// Runs scrypt (RFC 7914).
Result<PairingKey> PairingKey::make(std::string_view code, std::string_view nonce) {
    std::array<u8, 32> key{};
    if (code.size() != code_length || nonce.empty() ||
        EVP_PBE_scrypt(code.data(), code.size(), reinterpret_cast<const unsigned char*>(nonce.data()), nonce.size(),
                       scrypt_n, scrypt_r, scrypt_p, scrypt_memory, key.data(), key.size()) != 1) {
        return Error{ErrorCode::invalid_argument, "Cannot make the key of the pairing."};
    }
    return PairingKey(key);
}

/// Signs all that the screen says.
std::string PairingKey::proof(const PairingHello& hello, std::string_view server_key) const {
    return to_hex(hmac_sha256(key_, join({"screen", server_key, hello.device, hello.name, hello.nonce})));
}

/// Signs all that the program says. The key is different for each nonce, so an old answer does not work again.
std::string PairingKey::proof(const PairingReply& reply, std::string_view device, std::string_view server_key) const {
    return to_hex(hmac_sha256(key_, join({"program", server_key, device, reply.name, reply.server, reply.token})));
}

/// Uses the comparison of OpenSSL.
bool same_proof(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

/// Makes no code yet.
PairingCode::PairingCode(Show show, std::chrono::milliseconds lifetime) : show_(std::move(show)), lifetime_(lifetime) {}

/// Shows the new code under the lock, so that two connections cannot show two codes in the wrong order.
std::string PairingCode::get() {
    const std::lock_guard lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (code_.empty() || now >= end_ || wrong_ >= max_wrong) {
        code_ = make_pairing_code();
        end_ = now + lifetime_;
        wrong_ = 0;
        if (show_) {
            show_(code_);
        }
    }
    return code_;
}

/// The next get() makes a new code after the last permitted answer.
void PairingCode::wrong_answer() {
    const std::lock_guard lock(mutex_);
    ++wrong_;
}

/// Accepts each certificate for the connection. The proofs then show that both sides see the same key.
Result<PairedServer> pair_with_server(const std::string& url, const std::string& device, const std::string& name,
                                      PairingCode& code, const std::atomic<bool>& stop) {
    auto options = detail::websocket_options(url);
    if (!options) {
        return options.error();
    }
    if (!options.value().tls.enabled) {
        return Error{ErrorCode::invalid_argument, "The pairing needs an address that starts with https://."};
    }
    if (!net::has_tls()) {
        return Error{ErrorCode::unsupported, "This build has no encrypted connections."};
    }
    options.value().tls.any_server = true;
    options.value().path = "/api/v1/pair";
    RetryTimer timer;
    do {
        // The screen shows its code also when the program is away.
        (void)code.get();
        if (auto socket = net::connect_websocket(options.value())) {
            if (auto paired = offer(*socket.value(), device, name, code, stop)) {
                paired->url = url;
                return std::move(*paired);
            }
        }
    } while (wait_for(timer.next(), stop));
    return Error{ErrorCode::conflict, "The pairing was stopped."};
}

}  // namespace dc::client

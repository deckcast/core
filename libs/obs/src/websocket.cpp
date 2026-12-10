// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <deckcast/base/crypto.hpp>
#include <deckcast/obs/websocket.hpp>
#include <random>
#include <utility>
#include <vector>

#include "frame.hpp"
#include "socket.hpp"

namespace dc::obs {

namespace {

using detail::Frame;
using detail::FrameReader;
using detail::Opcode;
using detail::Socket;

/// The longest handshake response that the client reads.
constexpr std::size_t max_handshake = 16384;

/// Gives text in lower case (ASCII).
std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Removes the spaces at the two ends.
std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

/// Gives the value of a header in a response, or nothing. The name is in lower case.
std::optional<std::string> header_value(std::string_view response, std::string_view name) {
    std::size_t at = response.find("\r\n");
    while (at != std::string_view::npos && at + 2 < response.size()) {
        const std::size_t start = at + 2;
        const std::size_t end = response.find("\r\n", start);
        const std::string_view line =
            response.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        const std::size_t colon = line.find(':');
        if (colon != std::string_view::npos && lower(trim(line.substr(0, colon))) == name) {
            return std::string(trim(line.substr(colon + 1)));
        }
        at = end;
    }
    return std::nullopt;
}

/// A WebSocket client over a socket.
class SocketWebSocket final : public WebSocket {
public:
    /// Takes the connected socket and the bytes after the handshake.
    SocketWebSocket(Socket socket, std::vector<std::uint8_t> rest)
        : socket_(std::move(socket)), random_(std::random_device{}()) {
        reader_.feed(rest);
    }

    /// Closes the connection.
    ~SocketWebSocket() override { close(1001); }

    SocketWebSocket(const SocketWebSocket&) = delete;
    SocketWebSocket& operator=(const SocketWebSocket&) = delete;

    /// Sends one text message in one masked frame.
    Result<void> send_text(std::string_view text) override {
        if (!socket_.valid()) {
            return Error{ErrorCode::io, "The WebSocket connection is closed."};
        }
        return socket_.send_all(detail::encode_text(text, mask()));
    }

    /// Waits for one message.
    Result<std::optional<std::string>> receive(std::uint32_t timeout_ms) override {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::array<std::uint8_t, 8192> buffer{};
        while (true) {
            if (!socket_.valid()) {
                return Error{ErrorCode::io, "The WebSocket connection is closed."};
            }
            auto frame = reader_.next();
            if (!frame) {
                close(1002);
                return frame.error();
            }
            if (frame.value()) {
                auto message = handle(std::move(*frame.value()));
                if (!message) {
                    return message.error();
                }
                if (message.value()) {
                    return message;
                }
                continue;
            }
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            const std::uint32_t wait = left.count() > 0 ? static_cast<std::uint32_t>(left.count()) : 0;
            auto read = socket_.receive(buffer, wait);
            if (!read) {
                socket_.close();
                return read.error();
            }
            if (read.value() == 0) {
                return std::optional<std::string>{};
            }
            reader_.feed(std::span<const std::uint8_t>(buffer.data(), read.value()));
        }
    }

    /// Sends a close frame and closes the socket.
    void close(std::uint16_t code) override {
        if (!socket_.valid()) {
            return;
        }
        const auto payload = detail::close_payload(code, "");
        (void)socket_.send_all(detail::encode_frame(Opcode::close, payload, true, mask()));
        socket_.close();
    }

    /// Gives the close code of the other side.
    std::uint16_t close_code() const noexcept override { return close_code_; }

private:
    /// Handles one frame. Gives a message when one is complete.
    Result<std::optional<std::string>> handle(Frame frame) {
        switch (frame.opcode) {
            case Opcode::ping:
                if (auto sent = socket_.send_all(detail::encode_frame(Opcode::pong, frame.payload, true, mask()));
                    !sent) {
                    return sent.error();
                }
                return std::optional<std::string>{};
            case Opcode::pong: return std::optional<std::string>{};
            case Opcode::close: {
                std::string reason;
                if (frame.payload.size() >= 2) {
                    close_code_ = static_cast<std::uint16_t>((frame.payload[0] << 8) | frame.payload[1]);
                    reason.assign(frame.payload.begin() + 2, frame.payload.end());
                }
                close(close_code_ != 0 ? close_code_ : 1000);
                std::string message = "The WebSocket server closed the connection";
                if (close_code_ != 0) {
                    message += " with code " + std::to_string(close_code_);
                }
                if (!reason.empty()) {
                    message += ": " + reason;
                }
                return Error{ErrorCode::io, message + "."};
            }
            case Opcode::text:
            case Opcode::binary:
                if (in_message_) {
                    close(1002);
                    return Error{ErrorCode::parse, "A WebSocket message started before the last one ended."};
                }
                message_.assign(frame.payload.begin(), frame.payload.end());
                in_message_ = !frame.fin;
                break;
            case Opcode::continuation:
                if (!in_message_) {
                    close(1002);
                    return Error{ErrorCode::parse, "A WebSocket continuation frame came without a message."};
                }
                message_.append(frame.payload.begin(), frame.payload.end());
                in_message_ = !frame.fin;
                break;
        }
        if (in_message_) {
            return std::optional<std::string>{};
        }
        return std::optional<std::string>{std::move(message_)};
    }

    /// Gives a new random mask key.
    std::array<std::uint8_t, 4> mask() {
        const auto value = static_cast<std::uint32_t>(random_());
        return {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8),
                static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>(value >> 24)};
    }

    Socket socket_;
    FrameReader reader_;
    std::mt19937 random_;
    std::string message_;
    bool in_message_{false};
    std::uint16_t close_code_{0};
};

}  // namespace

/// Connects and does the opening handshake.
Result<std::unique_ptr<WebSocket>> connect_websocket(const WebSocketOptions& options) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeout_ms);
    auto socket = Socket::connect(options.host, options.port, options.timeout_ms);
    if (!socket) {
        return socket.error();
    }
    std::random_device random;
    std::array<std::uint8_t, 16> nonce{};
    for (auto& byte : nonce) {
        byte = static_cast<std::uint8_t>(random());
    }
    const std::string key = to_base64(nonce);
    std::string host = options.host;
    if (host.find(':') != std::string::npos) {
        host = "[" + host + "]";
    }
    std::string request = "GET " + (options.path.empty() ? std::string("/") : options.path) + " HTTP/1.1\r\n";
    request += "Host: " + host + ":" + std::to_string(options.port) + "\r\n";
    request += "Upgrade: websocket\r\nConnection: Upgrade\r\n";
    request += "Sec-WebSocket-Key: " + key + "\r\n";
    request += "Sec-WebSocket-Version: 13\r\n";
    if (!options.protocol.empty()) {
        request += "Sec-WebSocket-Protocol: " + options.protocol + "\r\n";
    }
    request += "\r\n";
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(request.data());
    if (auto sent = socket.value().send_all(std::span<const std::uint8_t>(bytes, request.size())); !sent) {
        return sent.error();
    }

    std::string response;
    std::array<std::uint8_t, 4096> buffer{};
    std::size_t end = std::string::npos;
    while (end == std::string::npos) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return Error{ErrorCode::io, "The WebSocket handshake timed out."};
        }
        auto read = socket.value().receive(buffer, static_cast<std::uint32_t>(left.count()));
        if (!read) {
            return read.error();
        }
        response.append(reinterpret_cast<const char*>(buffer.data()), read.value());
        end = response.find("\r\n\r\n");
        if (end == std::string::npos && response.size() > max_handshake) {
            return Error{ErrorCode::parse, "The WebSocket handshake response is too long."};
        }
    }
    const std::string head = response.substr(0, end + 2);
    const std::size_t space = head.find(' ');
    if (head.rfind("HTTP/1.1 ", 0) != 0 || space == std::string::npos || head.compare(space + 1, 3, "101") != 0) {
        const std::string status = head.substr(0, head.find("\r\n"));
        return Error{ErrorCode::parse, "The server did not accept the WebSocket connection: " + status};
    }
    const auto upgrade = header_value(head, "upgrade");
    const auto accept = header_value(head, "sec-websocket-accept");
    if (!upgrade || lower(*upgrade) != "websocket" || !accept || *accept != detail::accept_key(key)) {
        return Error{ErrorCode::parse, "The WebSocket handshake response is not valid."};
    }
    if (!options.protocol.empty()) {
        const auto protocol = header_value(head, "sec-websocket-protocol");
        if (!protocol || *protocol != options.protocol) {
            return Error{ErrorCode::parse,
                         "The server does not speak the WebSocket protocol " + options.protocol + "."};
        }
    }
    std::vector<std::uint8_t> rest(response.begin() + static_cast<std::ptrdiff_t>(end + 4), response.end());
    return std::unique_ptr<WebSocket>(new SocketWebSocket(std::move(socket).value(), std::move(rest)));
}

}  // namespace dc::obs

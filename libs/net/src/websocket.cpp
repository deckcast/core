// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/net/websocket.hpp>
#include <random>
#include <utility>
#include <vector>

#include "socket.hpp"
#include "tls.hpp"
#include "websocket_frame.hpp"

namespace dc::net {

namespace {

using detail::Frame;
using detail::FrameReader;
using detail::Opcode;
using detail::Socket;
using detail::Stream;

/// The longest handshake response that the client reads.
constexpr usize max_handshake = 16384;

using text::ascii_lower;
using text::trim;

/// Gives the value of a header in a response, or nothing. The name is in lower case.
std::optional<std::string> header_value(std::string_view response, std::string_view name) {
    usize at = response.find("\r\n");
    while (at != std::string_view::npos && at + 2 < response.size()) {
        const usize start = at + 2;
        const usize end = response.find("\r\n", start);
        const std::string_view line =
            response.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        const usize colon = line.find(':');
        if (colon != std::string_view::npos && ascii_lower(trim(line.substr(0, colon))) == name) {
            return std::string(trim(line.substr(colon + 1)));
        }
        at = end;
    }
    return std::nullopt;
}

/// A WebSocket client over a connection.
class StreamWebSocket final : public WebSocket {
public:
    /// Takes the connection, the key of the server and the bytes after the handshake.
    StreamWebSocket(std::unique_ptr<Stream> stream, std::string server_key, const std::vector<u8>& rest)
        : stream_(std::move(stream)), server_key_(std::move(server_key)), random_(std::random_device{}()) {
        reader_.feed(rest);
    }

    /// Closes the connection.
    ~StreamWebSocket() override { close(1001); }

    StreamWebSocket(const StreamWebSocket&) = delete;
    StreamWebSocket& operator=(const StreamWebSocket&) = delete;

    /// Sends one text message in one masked frame.
    Result<void> send_text(std::string_view text) override {
        if (!stream_->valid()) {
            return Error{ErrorCode::io, "The WebSocket connection is closed."};
        }
        return stream_->send_all(detail::encode_text(text, mask()));
    }

    /// Waits for one message.
    Result<std::optional<std::string>> receive(u32 timeout_ms) override {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::array<u8, 8192> buffer{};
        while (true) {
            if (!stream_->valid()) {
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
            const u32 wait = left.count() > 0 ? static_cast<u32>(left.count()) : 0;
            auto read = stream_->receive(buffer, wait);
            if (!read) {
                stream_->close();
                return read.error();
            }
            if (read.value() == 0) {
                return std::optional<std::string>{};
            }
            reader_.feed(std::span<const u8>(buffer.data(), read.value()));
        }
    }

    /// Sends a close frame and closes the socket.
    void close(u16 code) override {
        if (!stream_->valid()) {
            return;
        }
        const auto payload = detail::close_payload(code, "");
        (void)stream_->send_all(detail::encode_frame(Opcode::close, payload, true, mask()));
        stream_->close();
    }

    /// Gives the close code of the other side.
    u16 close_code() const noexcept override { return close_code_; }

    /// Gives the fingerprint of the key of the server.
    std::string server_key() const override { return server_key_; }

private:
    /// Handles one frame. Gives a message when one is complete.
    Result<std::optional<std::string>> handle(Frame frame) {
        switch (frame.opcode) {
            case Opcode::ping:
                if (auto sent = stream_->send_all(detail::encode_frame(Opcode::pong, frame.payload, true, mask()));
                    !sent) {
                    return sent.error();
                }
                return std::optional<std::string>{};
            case Opcode::pong: return std::optional<std::string>{};
            case Opcode::close: {
                std::string reason;
                if (frame.payload.size() >= 2) {
                    close_code_ = static_cast<u16>((frame.payload[0] << 8) | frame.payload[1]);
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
    std::array<u8, 4> mask() {
        const auto value = static_cast<u32>(random_());
        return {static_cast<u8>(value), static_cast<u8>(value >> 8), static_cast<u8>(value >> 16),
                static_cast<u8>(value >> 24)};
    }

    std::unique_ptr<Stream> stream_;
    std::string server_key_;
    FrameReader reader_;
    std::mt19937 random_;
    std::string message_;
    bool in_message_{false};
    u16 close_code_{0};
};

}  // namespace

/// Connects and does the opening handshake.
Result<std::unique_ptr<WebSocket>> connect_websocket(const WebSocketOptions& options) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeout_ms);
    auto socket = Socket::connect(options.host, options.port, options.timeout_ms);
    if (!socket) {
        return socket.error();
    }
    std::unique_ptr<Stream> stream;
    std::string server_key;
    if (options.tls.enabled) {
        auto tls = detail::start_tls(std::move(socket).value(), options.host, options.tls, options.timeout_ms);
        if (!tls) {
            return tls.error();
        }
        stream = std::move(tls.value().stream);
        server_key = std::move(tls.value().server_key);
    } else {
        stream = std::make_unique<Socket>(std::move(socket).value());
    }
    std::random_device random;
    std::array<u8, 16> nonce{};
    for (auto& byte : nonce) {
        byte = static_cast<u8>(random());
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
    for (const auto& [name, value] : options.headers) {
        if ((name + value).find_first_of("\r\n") != std::string::npos) {
            return Error{ErrorCode::invalid_argument, "A header of the WebSocket request is not correct."};
        }
        request += name + ": " + value + "\r\n";
    }
    request += "\r\n";
    const auto* bytes = reinterpret_cast<const u8*>(request.data());
    if (auto sent = stream->send_all(std::span<const u8>(bytes, request.size())); !sent) {
        return sent.error();
    }

    std::string response;
    std::array<u8, 4096> buffer{};
    usize end = std::string::npos;
    while (end == std::string::npos) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return Error{ErrorCode::io, "The WebSocket handshake timed out."};
        }
        auto read = stream->receive(buffer, static_cast<u32>(left.count()));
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
    const usize space = head.find(' ');
    if (head.rfind("HTTP/1.1 ", 0) != 0 || space == std::string::npos || head.compare(space + 1, 3, "101") != 0) {
        const std::string status = head.substr(0, head.find("\r\n"));
        return Error{ErrorCode::parse, "The server did not accept the WebSocket connection: " + status};
    }
    const auto upgrade = header_value(head, "upgrade");
    const auto accept = header_value(head, "sec-websocket-accept");
    if (!upgrade || ascii_lower(*upgrade) != "websocket" || !accept || *accept != detail::accept_key(key)) {
        return Error{ErrorCode::parse, "The WebSocket handshake response is not valid."};
    }
    if (!options.protocol.empty()) {
        const auto protocol = header_value(head, "sec-websocket-protocol");
        if (!protocol || *protocol != options.protocol) {
            return Error{ErrorCode::parse,
                         "The server does not speak the WebSocket protocol " + options.protocol + "."};
        }
    }
    const std::vector<u8> rest(response.begin() + static_cast<ssize>(end + 4), response.end());
    return std::unique_ptr<WebSocket>(new StreamWebSocket(std::move(stream), std::move(server_key), rest));
}

}  // namespace dc::net

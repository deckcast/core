// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/obs/websocket.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "frame.hpp"
#include "socket.hpp"

namespace {

using namespace dc::obs;
using detail::Frame;
using detail::FrameReader;
using detail::Opcode;
using detail::Socket;

/// The server side of one test connection, over a real loopback socket.
class Peer {
public:
    /// Takes the accepted connection.
    explicit Peer(Socket socket) : socket_(std::move(socket)) {}

    /// Reads the handshake request. Gives the request text.
    std::string read_request() {
        std::string text;
        std::array<std::uint8_t, 1024> buffer{};
        while (text.find("\r\n\r\n") == std::string::npos) {
            auto n = socket_.receive(buffer, 2000);
            if (!n || n.value() == 0) {
                return text;
            }
            text.append(reinterpret_cast<const char*>(buffer.data()), n.value());
        }
        return text;
    }

    /// Sends raw text.
    void send_raw(const std::string& text) {
        (void)socket_.send_all(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    }

    /// Sends one unmasked frame.
    void send_frame(Opcode opcode, const std::string& payload, bool fin = true) {
        const std::vector<std::uint8_t> bytes(payload.begin(), payload.end());
        (void)socket_.send_all(detail::encode_frame(opcode, bytes, fin, std::nullopt));
    }

    /// Reads one frame from the client.
    std::optional<Frame> read_frame() {
        std::array<std::uint8_t, 4096> buffer{};
        while (true) {
            auto frame = reader_.next();
            if (!frame) {
                return std::nullopt;
            }
            if (frame.value()) {
                return std::move(*frame.value());
            }
            auto n = socket_.receive(buffer, 2000);
            if (!n || n.value() == 0) {
                return std::nullopt;
            }
            reader_.feed(std::span<const std::uint8_t>(buffer.data(), n.value()));
        }
    }

private:
    Socket socket_;
    FrameReader reader_;
};

/// Gives the value of a header line in a request.
std::string request_header(const std::string& request, const std::string& name) {
    const std::size_t at = request.find(name + ": ");
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t start = at + name.size() + 2;
    return request.substr(start, request.find("\r\n", start) - start);
}

/// Accepts the handshake of a request, with a subprotocol.
std::string accept_response(const std::string& request, const std::string& protocol) {
    std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n";
    response += "Sec-WebSocket-Accept: " + detail::accept_key(request_header(request, "Sec-WebSocket-Key")) + "\r\n";
    if (!protocol.empty()) {
        response += "Sec-WebSocket-Protocol: " + protocol + "\r\n";
    }
    return response + "\r\n";
}

/// Runs a server for one connection on a thread, and gives the options to reach it.
class Server {
public:
    /// Listens and starts the thread that runs script on the connection.
    explicit Server(std::function<void(Peer&)> script) {
        auto listener = Socket::listen_local();
        EXPECT_TRUE(listener.ok());
        listener_ = std::move(listener).value();
        port_ = listener_.port();
        thread_ = std::thread([this, script = std::move(script)] {
            auto socket = listener_.accept(5000);
            if (!socket) {
                return;
            }
            Peer peer(std::move(socket).value());
            script(peer);
        });
    }

    /// Waits for the thread.
    ~Server() { join(); }

    /// Waits for the thread to end.
    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /// Gives the options to connect, with a subprotocol.
    WebSocketOptions options(const std::string& protocol = "test.json") const {
        WebSocketOptions options;
        options.host = "127.0.0.1";
        options.port = port_;
        options.protocol = protocol;
        options.timeout_ms = 3000;
        return options;
    }

private:
    Socket listener_;
    std::uint16_t port_{0};
    std::thread thread_;
};

/// The client does the handshake, sends masked text and receives text.
TEST(WebSocket, HandshakeAndEcho) {
    std::string request;
    Server server([&](Peer& peer) {
        request = peer.read_request();
        peer.send_raw(accept_response(request, "test.json"));
        auto frame = peer.read_frame();
        ASSERT_TRUE(frame.has_value());
        peer.send_frame(Opcode::text, "echo:" + std::string(frame->payload.begin(), frame->payload.end()));
        (void)peer.read_frame();
    });
    auto socket = connect_websocket(server.options());
    ASSERT_TRUE(socket.ok()) << socket.error().message;
    ASSERT_TRUE(socket.value()->send_text("hello").ok());
    auto message = socket.value()->receive(3000);
    ASSERT_TRUE(message.ok());
    ASSERT_TRUE(message.value().has_value());
    EXPECT_EQ(*message.value(), "echo:hello");
    socket.value()->close();
    server.join();
    EXPECT_NE(request.find("GET / HTTP/1.1\r\n"), std::string::npos);
    EXPECT_EQ(request_header(request, "Sec-WebSocket-Version"), "13");
    EXPECT_EQ(request_header(request, "Sec-WebSocket-Protocol"), "test.json");
}

/// The client answers a ping, joins a message in parts, and gives nothing after a timeout.
TEST(WebSocket, PingFragmentsAndTimeout) {
    std::optional<Frame> pong;
    Server server([&](Peer& peer) {
        peer.send_raw(accept_response(peer.read_request(), "test.json"));
        peer.send_frame(Opcode::ping, "p1");
        peer.send_frame(Opcode::text, "ab", false);
        peer.send_frame(Opcode::continuation, "cd", false);
        peer.send_frame(Opcode::continuation, "ef", true);
        pong = peer.read_frame();
        (void)peer.read_frame();
    });
    auto socket = connect_websocket(server.options());
    ASSERT_TRUE(socket.ok()) << socket.error().message;
    auto message = socket.value()->receive(3000);
    ASSERT_TRUE(message.ok());
    ASSERT_TRUE(message.value().has_value());
    EXPECT_EQ(*message.value(), "abcdef");
    auto nothing = socket.value()->receive(50);
    ASSERT_TRUE(nothing.ok());
    EXPECT_FALSE(nothing.value().has_value());
    socket.value()->close();
    socket.value().reset();
    server.join();
    ASSERT_TRUE(pong.has_value());
    EXPECT_EQ(pong->opcode, Opcode::pong);
    EXPECT_EQ(std::string(pong->payload.begin(), pong->payload.end()), "p1");
}

/// A close frame from the server gives an error and the close code.
TEST(WebSocket, ServerCloseGivesTheCode) {
    Server server([](Peer& peer) {
        peer.send_raw(accept_response(peer.read_request(), "test.json"));
        peer.send_frame(Opcode::close, std::string("\x0F\xA9", 2) + "Authentication failed.");
        (void)peer.read_frame();
    });
    auto socket = connect_websocket(server.options());
    ASSERT_TRUE(socket.ok()) << socket.error().message;
    auto message = socket.value()->receive(3000);
    ASSERT_FALSE(message.ok());
    EXPECT_EQ(socket.value()->close_code(), 4009);
    EXPECT_NE(message.error().message.find("Authentication failed."), std::string::npos);
    EXPECT_FALSE(socket.value()->send_text("x").ok());
}

/// A server that refuses the upgrade gives a parse error.
TEST(WebSocket, RefusedUpgrade) {
    Server server([](Peer& peer) {
        (void)peer.read_request();
        peer.send_raw("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
    });
    auto socket = connect_websocket(server.options());
    ASSERT_FALSE(socket.ok());
    EXPECT_EQ(socket.error().code, dc::ErrorCode::parse);
}

/// A wrong accept key or a missing subprotocol gives a parse error.
TEST(WebSocket, WrongAcceptKeyOrProtocol) {
    {
        Server server([](Peer& peer) {
            (void)peer.read_request();
            peer.send_raw(
                "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Accept: AAAA\r\nSec-WebSocket-Protocol: test.json\r\n\r\n");
        });
        auto socket = connect_websocket(server.options());
        ASSERT_FALSE(socket.ok());
        EXPECT_EQ(socket.error().code, dc::ErrorCode::parse);
    }
    {
        Server server([](Peer& peer) { peer.send_raw(accept_response(peer.read_request(), "")); });
        auto socket = connect_websocket(server.options());
        ASSERT_FALSE(socket.ok());
        EXPECT_EQ(socket.error().code, dc::ErrorCode::parse);
    }
}

/// Frames that come in the same packet as the handshake response are not lost.
TEST(WebSocket, FrameWithTheHandshake) {
    Server server([](Peer& peer) {
        const std::string response = accept_response(peer.read_request(), "test.json");
        const auto frame = detail::encode_text("early", std::nullopt);
        peer.send_raw(response + std::string(frame.begin(), frame.end()));
        (void)peer.read_frame();
    });
    auto socket = connect_websocket(server.options());
    ASSERT_TRUE(socket.ok()) << socket.error().message;
    auto message = socket.value()->receive(3000);
    ASSERT_TRUE(message.ok());
    ASSERT_TRUE(message.value().has_value());
    EXPECT_EQ(*message.value(), "early");
}

/// A port where nothing listens gives an io error.
TEST(WebSocket, NothingListens) {
    std::uint16_t port = 0;
    {
        auto listener = Socket::listen_local();
        ASSERT_TRUE(listener.ok());
        port = listener.value().port();
    }
    WebSocketOptions options;
    options.port = port;
    options.timeout_ms = 1000;
    auto socket = connect_websocket(options);
    ASSERT_FALSE(socket.ok());
    EXPECT_EQ(socket.error().code, dc::ErrorCode::io);
}

}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/art_net.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <string_view>
#include <thread>

#if defined(DC_CONTROL_HAS_NET)
#include <deckcast/net/datagram_socket.hpp>
#endif

namespace dc::control {
namespace {

/// Writes a text at a place of a message.
void put(std::vector<u8>& message, usize at, std::string_view text) {
    std::ranges::copy(text, message.begin() + static_cast<ssize>(at));
}

/// Makes the answer of a node with two outputs: universes 0x1230 and 0x1235. The test does not use the constants of the
/// library, so that a wrong place in the library is found.
std::vector<u8> node_answer(std::string_view long_name = "Truss node") {
    std::vector<u8> out(239, 0);
    put(out, 0, "Art-Net");
    out[9] = 0x21;
    out[18] = 0x12;
    out[19] = 0x03;
    put(out, 26, "Short");
    put(out, 44, long_name);
    out[173] = 3;
    out[174] = 0x80;
    out[175] = 0xC0;
    out[176] = 0x40;  // An input.
    out[190] = 0x00;
    out[191] = 0x05;
    out[192] = 0x07;
    return out;
}

/// The bytes of a DMX message agree with the specification.
TEST(ArtNet, DmxMessage) {
    DmxFrame frame{};
    frame[0] = 1;
    frame[511] = 2;
    ArtDmxMessage out;
    write_art_dmx(0x1235, 9, frame, out);
    const std::array<u8, 18> head{'A',  'r', 't', '-', 'N', 'e',  't',  0,    0x00,
                                  0x50, 0,   14,  9,   0,   0x35, 0x12, 0x02, 0x00};
    EXPECT_TRUE(std::ranges::equal(std::span(out).first(18), head));
    EXPECT_EQ(out[18], 1);
    EXPECT_EQ(out.back(), 2);
}

/// The question has the version and no flags.
TEST(ArtNet, PollMessage) {
    EXPECT_EQ(art_poll(), (std::array<u8, 14>{'A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x20, 0, 14, 0, 0}));
}

/// The answer gives the name and the outputs, but not the inputs. Other messages give no node.
TEST(ArtNet, PollReply) {
    auto message = node_answer();
    auto node = read_art_poll_reply(message);
    ASSERT_TRUE(node.has_value());
    EXPECT_EQ(node->name, "Truss node");
    EXPECT_EQ(node->universes, (std::vector<u16>{0x1230, 0x1235}));

    EXPECT_EQ(read_art_poll_reply(node_answer(std::string(64, '\0')))->name, "Short");
    EXPECT_EQ(read_art_poll_reply(node_answer("a\nb\x90"))->name, "a b ");
    EXPECT_EQ(read_art_poll_reply(node_answer(std::string(64, 'x')))->name, std::string(64, 'x'));

    message.resize(207);
    EXPECT_TRUE(read_art_poll_reply(message).has_value());
    message.resize(206);
    EXPECT_FALSE(read_art_poll_reply(message).has_value());
    message = node_answer();
    message[9] = 0x20;
    EXPECT_FALSE(read_art_poll_reply(message).has_value());
    EXPECT_FALSE(read_art_poll_reply({}).has_value());
}

#if defined(DC_CONTROL_HAS_NET)

using net::DatagramSocket;
using net::Endpoint;

/// A node inside this computer.
class FakeNode {
public:
    /// Opens a free port.
    FakeNode() : socket_(DatagramSocket::open_port(0).value()) {}

    /// Gives settings for a light port that uses this node.
    [[nodiscard]] ArtNetOptions options() const {
        return {.first_universe = 0x1235, .loopback = true, .node_port = socket_.port(), .own_port = 0};
    }

    /// Waits for a message and gives its bytes, or no bytes after the time.
    std::vector<u8> receive(int time_ms = 2000) {
        DatagramSocket::wait({&socket_, 1}, std::chrono::milliseconds(time_ms));
        std::array<u8, 1024> buffer{};
        const auto got = socket_.receive(buffer, from_);
        return {got.begin(), got.end()};
    }

    /// Answers the sender of the last message.
    void answer(std::span<const u8> message) { ASSERT_TRUE(socket_.send(from_, message).ok()); }

private:
    DatagramSocket socket_;
    Endpoint from_;
};

/// Calls poll() until the port has a hint or a device that the test expects, because a message needs some time.
template <class Done>
void poll_until(LightPort& port, s64 now_ms, const Done& done) {
    for (int i = 0; i < 400 && !done(port.devices()); ++i) {
        ASSERT_TRUE(port.poll(now_ms).ok());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

/// The port finds the node, sends only the universe that the node uses, and forgets a node that does not answer.
TEST(ArtNetPort, FindsNodes) {
    FakeNode node;
    const auto port = make_art_net_port(node.options()).value();
    ASSERT_TRUE(port->open(2).ok());
    ASSERT_TRUE(port->poll(0).ok());
    EXPECT_EQ(port->devices().hint, "No Art-Net device answered.");
    const auto question = node.receive();
    EXPECT_TRUE(std::ranges::equal(question, art_poll()));
    node.answer(std::vector<u8>{1, 2, 3});  // Not an Art-Net message.
    node.answer(node_answer());
    poll_until(*port, 10, [](const LightDevices& d) { return !d.names.empty(); });
    ASSERT_EQ(port->devices().names, std::vector<std::string>{"Truss node"});
    EXPECT_TRUE(port->devices().hint.empty());

    std::vector<DmxFrame> frames(2);
    frames[0][0] = 77;
    ASSERT_TRUE(port->send(frames).ok());
    const auto dmx = node.receive();
    ASSERT_EQ(dmx.size(), 530U);
    EXPECT_EQ(dmx[12], 1);
    EXPECT_EQ(dmx[14], 0x35);
    EXPECT_EQ(dmx[18], 77);
    EXPECT_TRUE(node.receive(50).empty()) << "The node does not use the second universe.";

    ASSERT_TRUE(port->poll(2699).ok());
    EXPECT_TRUE(node.receive(50).empty()) << "It is too early for the next question.";
    ASSERT_TRUE(port->poll(2700).ok());
    EXPECT_EQ(node.receive().size(), 14U);
    ASSERT_TRUE(port->poll(8000).ok());
    EXPECT_FALSE(port->devices().names.empty());
    ASSERT_TRUE(port->poll(9000).ok());
    EXPECT_TRUE(port->devices().names.empty());
}

/// A node with a different universe is not used, and the hint tells the user the number.
TEST(ArtNetPort, OtherUniverse) {
    FakeNode node;
    auto options = node.options();
    options.first_universe = 0;
    const auto port = make_art_net_port(options).value();
    ASSERT_TRUE(port->open(1).ok());
    ASSERT_TRUE(port->poll(0).ok());
    ASSERT_FALSE(node.receive().empty());
    node.answer(node_answer());
    poll_until(*port, 10, [](const LightDevices& d) { return d.hint.starts_with("Truss"); });
    EXPECT_EQ(port->devices().hint, "Truss node uses universe 4656, not universe 0.");
    EXPECT_TRUE(port->devices().names.empty());
}

/// With an address the port sends all the universes and asks no question. The sequence never becomes 0.
TEST(ArtNetPort, FixedAddress) {
    FakeNode node;
    auto options = node.options();
    options.address = "127.0.0.1";
    const auto port = make_art_net_port(options).value();
    ASSERT_TRUE(port->open(2).ok());
    ASSERT_TRUE(port->poll(0).ok());
    EXPECT_EQ(port->devices().names, std::vector<std::string>{"127.0.0.1"});
    const std::vector<DmxFrame> frames(2);
    for (int i = 0; i < 256; ++i) {
        ASSERT_TRUE(port->send(frames).ok());
        const auto first = node.receive();
        const auto second = node.receive();
        ASSERT_EQ(first.size(), 530U);
        ASSERT_EQ(second.size(), 530U);
        EXPECT_EQ(first[12], i % 255 + 1);
        EXPECT_EQ(first[14], 0x35);
        EXPECT_EQ(second[14], 0x36);
    }
}

/// Wrong settings give an error.
TEST(ArtNetPort, WrongSettings) {
    EXPECT_EQ(make_art_net_port({.address = "node.local"}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(make_art_net_port({.first_universe = 0x8000}).error().code, ErrorCode::invalid_argument);
}

#else

/// A build with no network tells it.
TEST(ArtNetPort, NoNetwork) {
    EXPECT_EQ(make_art_net_port().error().code, ErrorCode::unsupported);
}

#endif

}  // namespace
}  // namespace dc::control

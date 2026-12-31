// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The light port of Art-Net. The build has this file only when it has dc_net.

#include <deckcast/control/art_net.hpp>
#include <deckcast/net/datagram_socket.hpp>

#include <algorithm>
#include <utility>

namespace dc::control {

namespace {

using net::DatagramSocket;
using net::Endpoint;

/// The time between two questions to the nodes. The specification gives 2.5 to 3 seconds.
constexpr s64 ask_ms = 2700;
/// A node that does not answer for this time is gone. It is the time of two questions and of the longest answer, so one
/// lost message has no effect.
constexpr s64 gone_ms = 2 * ask_ms + 3000;
/// The highest number of outputs in the list. It stops a wrong device from filling the memory.
constexpr usize max_outputs = 256;

/// Sends to one node, or to all the nodes that it finds.
class ArtNetPort final : public LightPort {
public:
    /// Uses the fixed address, or finds the nodes when there is none.
    ArtNetPort(ArtNetOptions options, std::optional<u32> address) : options_(std::move(options)), address_(address) {}

    /// Gives the name for the user.
    [[nodiscard]] std::string name() const override { return "Art-Net"; }

    /// Opens the UDP port. A second program on this computer can also have it open.
    Result<void> open(usize universes) override {
        universes_ = universes;
        auto socket = DatagramSocket::open_port(options_.own_port);
        if (!socket) {
            return socket.error();
        }
        socket_.emplace(std::move(socket).value());
        ask_at_ = 0;
        return {};
    }

    /// Reads the answers and asks again when it is time. A fixed address needs no answer.
    Result<void> poll(s64 now_ms) override {
        if (address_) {
            devices_.names = {options_.address};
            return {};
        }
        read_answers(now_ms);
        if (now_ms >= ask_at_) {
            ask();
            ask_at_ = now_ms + ask_ms;
        }
        std::erase_if(outputs_, [now_ms](const Output& o) { return now_ms - o.seen_ms > gone_ms; });
        update_devices();
        return {};
    }

    /// Sends each universe to the nodes that use it. One node that the network does not reach does not stop the others.
    Result<void> send(std::span<const DmxFrame> universes) override {
        sequence_ = sequence_ == 255 ? u8{1} : static_cast<u8>(sequence_ + 1);
        std::optional<Error> error;
        bool arrived = false;
        for (usize i = 0; i < universes.size(); ++i) {
            const usize universe = options_.first_universe + i;
            if (universe > art_net_last_universe) {
                break;
            }
            write_art_dmx(static_cast<u16>(universe), sequence_, universes[i], message_);
            const auto send_to = [&](u32 address) {
                const auto sent = socket_->send({address, options_.node_port}, message_);
                arrived = arrived || sent.ok();
                if (!sent) {
                    error = sent.error();
                }
            };
            if (address_) {
                send_to(*address_);
                continue;
            }
            for (const Output& output : outputs_) {
                if (output.universe == universe) {
                    send_to(output.address);
                }
            }
        }
        if (error && !arrived) {
            return *error;
        }
        return {};
    }

    /// Closes the UDP port and forgets the nodes.
    void close() noexcept override {
        socket_.reset();
        outputs_.clear();
        devices_ = {};
    }

private:
    /// One output of a node.
    struct Output {
        u32 address{0};    // The address of the node.
        u16 universe{0};   // The universe of the output.
        s64 seen_ms{0};    // The time of the last answer.
        std::string name;  // The name of the node.
    };

    /// Sends the question to each network of this computer. A network that does not take it has no nodes for us.
    void ask() {
        for (const net::LocalInterface& card : net::local_interfaces(options_.loopback)) {
            const u32 to = options_.loopback ? card.address : card.broadcast();
            (void)socket_->send({to, options_.node_port}, art_poll());
        }
    }

    /// Adds the outputs of the nodes that answered. A node with more than four outputs sends more than one answer.
    void read_answers(s64 now_ms) {
        std::array<u8, 1024> buffer;
        Endpoint from;
        // The limit stops a device that sends without a pause from holding the thread.
        for (int i = 0; i < 500; ++i) {
            const auto message = socket_->receive(buffer, from);
            if (message.empty()) {
                return;
            }
            const auto node = read_art_poll_reply(message);
            if (!node) {
                continue;
            }
            for (const u16 universe : node->universes) {
                add({from.address, universe, now_ms, node->name.empty() ? net::ipv4_text(from.address) : node->name});
            }
        }
    }

    /// Adds an output, or updates its time and its name.
    void add(Output output) {
        const auto old = std::ranges::find_if(
            outputs_, [&](const Output& o) { return o.address == output.address && o.universe == output.universe; });
        if (old != outputs_.end()) {
            *old = std::move(output);
        } else if (outputs_.size() < max_outputs) {
            outputs_.push_back(std::move(output));
        }
    }

    /// Gives the names of the nodes that get at least one universe, each name one time.
    void update_devices() {
        devices_.names.clear();
        for (const Output& o : outputs_) {
            const bool used =
                o.universe >= options_.first_universe && o.universe < options_.first_universe + universes_;
            if (used && std::ranges::find(devices_.names, o.name) == devices_.names.end()) {
                devices_.names.push_back(o.name);
            }
        }
        if (!devices_.names.empty()) {
            devices_.hint.clear();
        } else if (outputs_.empty()) {
            devices_.hint = "No Art-Net device answered.";
        } else {
            devices_.hint = outputs_.front().name + " uses universe " + std::to_string(outputs_.front().universe) +
                            ", not universe " + std::to_string(options_.first_universe) + ".";
        }
    }

    const ArtNetOptions options_;
    const std::optional<u32> address_;
    std::optional<DatagramSocket> socket_;
    std::vector<Output> outputs_;
    usize universes_{1};       // The number of universes of open().
    s64 ask_at_{0};            // The time of the next question.
    u8 sequence_{0};           // The number of the last frame.
    ArtDmxMessage message_{};  // The message that goes out.
};

}  // namespace

/// Tests the settings, so that the port itself cannot fail for them.
Result<std::unique_ptr<LightPort>> make_art_net_port(const ArtNetOptions& options) {
    const auto address = net::parse_ipv4(options.address);
    if (!options.address.empty() && !address) {
        return Error{ErrorCode::invalid_argument, "\"" + options.address + "\" is not an IPv4 address."};
    }
    if (options.first_universe > art_net_last_universe) {
        return Error{ErrorCode::invalid_argument, "The highest universe of Art-Net is 32767."};
    }
    return std::unique_ptr<LightPort>(std::make_unique<ArtNetPort>(options, address));
}

}  // namespace dc::control

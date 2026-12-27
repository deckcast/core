// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/local_service.hpp>

#include <deckcast/base/log.hpp>

#include <algorithm>
#include <array>
#include <thread>
#include <utility>

#include "datagram_socket.hpp"
#include "dns_message.hpp"
#include "service_records.hpp"

namespace dc::net {

namespace {

using detail::DatagramSocket;
using detail::Endpoint;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

/// The address of multicast DNS, 224.0.0.251.
constexpr u32 group_address = 0xE00000FB;
/// The largest message of multicast DNS.
constexpr usize max_message = 9000;
/// The time between two looks at the network connections of the computer.
constexpr std::chrono::seconds card_period{5};
/// The time between two answers to all computers on one interface (RFC 6762, section 6).
constexpr std::chrono::seconds group_period{1};
/// The time between two queries of a search. A message can get lost, for example on Wi-Fi.
constexpr milliseconds query_period{400};
/// The longest wait before a thread looks if it must stop.
constexpr milliseconds step{100};

/// Reads the messages that wait on the sockets, and gives the correct ones to a function.
template <class Use>
void read_messages(std::span<DatagramSocket> sockets, const Use& use) {
    std::array<u8, max_message> buffer{};
    for (usize i = 0; i < sockets.size(); ++i) {
        // The limit lets the thread look at its other work also when somebody sends without an end.
        for (int n = 0; n < 32; ++n) {
            Endpoint from;
            const auto bytes = sockets[i].receive(buffer, from);
            if (bytes.empty()) {
                break;
            }
            if (const auto message = detail::read_dns(bytes); message.ok()) {
                use(i, message.value(), from);
            }
        }
    }
}

/// Answers the searches on its own thread.
class Announcer final : public LocalAnnouncer {
public:
    /// Starts the thread.
    Announcer(const LocalService& service, const LocalNetwork& network)
        : records_(service), group_{group_address, network.port}, loopback_(network.loopback) {
        update_cards();
        thread_ = std::thread([this] { run(); });
    }

    /// Stops the thread, and tells the network about it.
    ~Announcer() override {
        stop_ = true;
        thread_.join();
        for (const DatagramSocket& socket : sockets_) {
            announce(socket, false);
        }
    }

    Announcer(const Announcer&) = delete;
    Announcer& operator=(const Announcer&) = delete;

private:
    /// The body of the thread.
    void run() {
        auto next_cards = Clock::now() + card_period;
        while (!stop_) {
            DatagramSocket::wait(sockets_, step);
            read_messages(sockets_, [this](usize i, const detail::DnsMessage& query, const Endpoint& from) {
                answer(i, query, from);
            });
            if (const auto now = Clock::now(); now >= next_cards) {
                next_cards = now + card_period;
                update_cards();
            }
        }
    }

    /// Opens a socket for each new interface, and closes the sockets of the interfaces that are gone.
    void update_cards() {
        const auto cards = detail::local_interfaces(loopback_);
        for (usize i = sockets_.size(); i-- > 0;) {
            if (std::ranges::find(cards, sockets_[i].card()) == cards.end()) {
                sockets_.erase(sockets_.begin() + static_cast<ssize>(i));
                last_group_.erase(last_group_.begin() + static_cast<ssize>(i));
            }
        }
        std::string error;
        for (const detail::LocalInterface& card : cards) {
            if (std::ranges::find(sockets_, card, &DatagramSocket::card) != sockets_.end()) {
                continue;
            }
            auto socket = DatagramSocket::open_group(card, group_);
            if (!socket) {
                error = socket.error().message;
                continue;
            }
            announce(socket.value(), true);
            sockets_.push_back(std::move(socket).value());
            last_group_.emplace_back();
        }
        if (error != last_error_ && !error.empty()) {
            log::warning("Other computers cannot find this program: " + error);
        }
        last_error_ = error;
    }

    /// Tells an interface about the start or the end of the service. A failure does not matter, because the other
    /// computers also ask.
    void announce(const DatagramSocket& socket, bool alive) const {
        if (const auto bytes = write_dns(records_.announcement(socket.card().address, alive)); bytes.ok()) {
            (void)socket.send(group_, bytes.value());
        }
    }

    /// Answers one query. A direct answer goes only to the own network, because the address of a sender can be false.
    void answer(usize i, const detail::DnsMessage& query, const Endpoint& from) {
        const DatagramSocket& socket = sockets_[i];
        const bool direct = from.port != group_.port;
        const auto now = Clock::now();
        if (direct ? !socket.card().reaches(from.address) : now - last_group_[i] < group_period) {
            return;
        }
        const auto reply = records_.answer(query, socket.card().address, direct);
        const auto bytes = reply ? write_dns(*reply) : Error{ErrorCode::not_found, ""};
        if (!bytes.ok()) {
            return;
        }
        if (!direct) {
            last_group_[i] = now;
        }
        (void)socket.send(direct ? from : group_, bytes.value());
    }

    const detail::ServiceRecords records_;
    const Endpoint group_;
    const bool loopback_;
    std::vector<DatagramSocket> sockets_;        ///< One for each interface. Only the thread uses them.
    std::vector<Clock::time_point> last_group_;  ///< For each socket, the time of the last answer to all.
    std::string last_error_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace

/// Finds the name in the list.
std::string LocalService::text(std::string_view key) const {
    const auto it = std::ranges::find(texts, key, &Fields::value_type::first);
    return it == texts.end() ? std::string() : it->second;
}

/// Writes one message as a test of the names, then starts the thread.
Result<std::unique_ptr<LocalAnnouncer>> LocalAnnouncer::start(const LocalService& service,
                                                              const LocalNetwork& network) {
    if (service.port == 0) {
        return Error{ErrorCode::invalid_argument, "A service needs a port."};
    }
    if (const auto test = write_dns(detail::ServiceRecords(service).announcement(0, true)); !test) {
        return test.error();
    }
    return std::unique_ptr<LocalAnnouncer>(std::make_unique<Announcer>(service, network));
}

/// Asks more than one time on each interface.
std::vector<LocalService> find_local_services(std::string_view type, milliseconds time, const std::atomic<bool>* stop,
                                              const LocalNetwork& network) {
    detail::ServiceCollector collector(type);
    const auto query = write_dns(collector.query());
    if (!query) {
        return {};
    }
    std::vector<DatagramSocket> sockets;
    for (const detail::LocalInterface& card : detail::local_interfaces(network.loopback)) {
        if (auto socket = DatagramSocket::open(card)) {
            sockets.push_back(std::move(socket).value());
        }
    }
    const auto end = Clock::now() + time;
    auto next_query = Clock::now();
    for (auto now = next_query; now < end && !(stop != nullptr && *stop); now = Clock::now()) {
        if (now >= next_query) {
            next_query = now + query_period;
            for (const DatagramSocket& socket : sockets) {
                (void)socket.send({group_address, network.port}, query.value());
            }
        }
        const auto left = std::chrono::ceil<milliseconds>(std::min(end, next_query) - now);
        DatagramSocket::wait(sockets, std::min(left, step));
        read_messages(sockets, [&collector](usize /*socket*/, const detail::DnsMessage& reply, const Endpoint& from) {
            collector.add(reply, from.address);
        });
    }
    return collector.services();
}

/// A network with no way to the internet still has the addresses of its interfaces.
std::string local_address() {
    if (const u32 address = detail::outgoing_address(); address != 0 && (address >> 24U) != 127) {
        return detail::ipv4_text(address);
    }
    const auto cards = detail::local_interfaces(false);
    return cards.empty() ? std::string() : detail::ipv4_text(cards.front().address);
}

}  // namespace dc::net

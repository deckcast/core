// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/datagram_socket.hpp>
#include <deckcast/net/local_service.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <string>

#include "service_records.hpp"

namespace dc::net {
namespace {

using std::chrono::milliseconds;

constexpr u32 address = 0xC0A80114;  // 192.168.1.20

/// A service with all its values.
LocalService vox(const std::string& name = "Vox on BAR-PC") {
    return {name, "_deckcast._tcp", "deckcast-3f2a", 8650, {{"product", "vox"}, {"key", std::string(64, 'a')}}, ""};
}

/// Makes a query with one question.
detail::DnsMessage ask(const std::string& name, detail::DnsType type) {
    detail::DnsMessage query;
    query.id = 7;
    query.questions = {{detail::dns_name(name), type}};
    return query;
}

/// A direct answer has all that a search needs, repeats the question, and is valid for a short time only.
TEST(LocalService, DirectAnswer) {
    const detail::ServiceRecords records(vox());
    const detail::ServiceCollector search("_deckcast._tcp");
    const auto reply = records.answer(search.query(), address, true);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->questions.size(), 1U);
    for (const auto* list : {&reply->answers, &reply->additional}) {
        for (const detail::DnsRecord& record : *list) {
            EXPECT_LE(record.ttl, 10U);
            EXPECT_FALSE(record.flush);
        }
    }
    // The answer must fit in one packet of Ethernet.
    EXPECT_LT(write_dns(*reply).value().size(), 1400U);

    detail::ServiceCollector found("_deckcast._tcp");
    found.add(*reply, address);
    found.add(*reply, address);
    ASSERT_EQ(found.services().size(), 1U);
    const LocalService service = found.services()[0];
    EXPECT_EQ(service.name, "Vox on BAR-PC");
    EXPECT_EQ(service.type, "_deckcast._tcp");
    EXPECT_EQ(service.host, "deckcast-3f2a");
    EXPECT_EQ(service.port, 8650);
    EXPECT_EQ(service.address, "192.168.1.20");
    EXPECT_EQ(service.text("product"), "vox");
    EXPECT_EQ(service.text("none"), "");
}

/// An answer to all keeps the long times. Each record can be asked for by its own name.
TEST(LocalService, AnswerToAll) {
    const detail::ServiceRecords records(vox());
    const auto reply = records.answer(ask("_deckcast._tcp.local", detail::DnsType::ptr), address, false);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->id, 0);
    EXPECT_TRUE(reply->questions.empty());
    EXPECT_EQ(reply->answers.at(0).ttl, 4500U);
    EXPECT_TRUE(reply->additional.at(0).flush);

    const auto host = records.answer(ask("DECKCAST-3f2a.local", detail::DnsType::a), address, false);
    ASSERT_TRUE(host.has_value());
    EXPECT_EQ(host->answers.at(0).address, address);
    const auto types = records.answer(ask("_services._dns-sd._udp.local", detail::DnsType::ptr), address, false);
    ASSERT_TRUE(types.has_value());
    EXPECT_EQ(types->answers.at(0).target, detail::dns_name("_deckcast._tcp.local"));
    EXPECT_FALSE(records.answer(ask("_ipp._tcp.local", detail::DnsType::ptr), address, false).has_value());
    EXPECT_FALSE(records.answer(ask("other.local", detail::DnsType::a), address, false).has_value());
}

/// A caller that knows the service gets no new answer, until half of the time is over.
TEST(LocalService, KnownAnswers) {
    const detail::ServiceRecords records(vox());
    auto query = ask("_deckcast._tcp.local", detail::DnsType::ptr);
    query.answers = {records.announcement(address, true).answers.at(0)};
    EXPECT_FALSE(records.answer(query, address, false).has_value());
    query.answers[0].ttl = 2000;
    EXPECT_TRUE(records.answer(query, address, false).has_value());
    // A reply is not a query, so two programs cannot answer each other without an end.
    query.reply = true;
    EXPECT_FALSE(records.answer(query, address, false).has_value());
}

/// The address of the sender has priority only when the service has it.
TEST(LocalService, Addresses) {
    const detail::ServiceRecords records(vox());
    const auto message = records.announcement(address, true);
    detail::ServiceCollector other("_deckcast._tcp");
    other.add(message, 0x0A000001);  // For example a router that repeats the messages between two networks.
    EXPECT_EQ(other.services().at(0).address, "192.168.1.20");
    detail::ServiceCollector end("_deckcast._tcp");
    end.add(records.announcement(address, false), address);
    EXPECT_TRUE(end.services().empty());
}

/// The interface answers only its own network.
TEST(LocalService, Networks) {
    const LocalInterface card{address, 0xFFFFFF00};
    EXPECT_TRUE(card.reaches(0xC0A801FE));
    EXPECT_FALSE(card.reaches(0xC0A80201));
    EXPECT_EQ(local_interfaces(true).at(0).address >> 24U, 127U);
}

/// Two programs on one computer are both found through the real sockets, and a program that ended is not found.
TEST(LocalService, Search) {
    const LocalNetwork network{45353, true};
    auto first = LocalAnnouncer::start(vox("Vox"), network);
    ASSERT_TRUE(first.ok()) << first.error().message;
    LocalService floor = vox("Floor");
    floor.port = 8651;
    const auto second = LocalAnnouncer::start(floor, network);
    ASSERT_TRUE(second.ok()) << second.error().message;
    const auto both = find_local_services("_deckcast._tcp", milliseconds(600), nullptr, network);
    ASSERT_EQ(both.size(), 2U);
    EXPECT_EQ(both[0].name, "Floor");
    EXPECT_EQ(both[0].port, 8651);
    EXPECT_EQ(both[1].address, "127.0.0.1");
    EXPECT_TRUE(find_local_services("_other._tcp", milliseconds(200), nullptr, network).empty());

    first.value().reset();
    EXPECT_EQ(find_local_services("_deckcast._tcp", milliseconds(300), nullptr, network).size(), 1U);
}

/// A stop ends the search at once. A wrong service does not start.
TEST(LocalService, StopAndMistakes) {
    const std::atomic<bool> stop{true};
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(find_local_services("_deckcast._tcp", std::chrono::minutes(1), &stop, {45354, true}).empty());
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(10));
    EXPECT_FALSE(LocalAnnouncer::start(vox(std::string(64, 'x')), {45354, true}).ok());
    LocalService no_port = vox();
    no_port.port = 0;
    EXPECT_FALSE(LocalAnnouncer::start(no_port, {45354, true}).ok());
}

/// The address of this computer is one of its interfaces, or empty with no network.
TEST(LocalAddress, IsAnInterface) {
    const std::string own = local_address();
    const auto cards = local_interfaces(false);
    EXPECT_EQ(own.empty(), cards.empty());
    EXPECT_TRUE(own.empty() || std::ranges::any_of(cards, [&own](const LocalInterface& card) {
                    return ipv4_text(card.address) == own;
                }));
}

/// Addresses are read and written, and text that is not an address gives no value.
TEST(DatagramSocket, Addresses) {
    EXPECT_EQ(parse_ipv4("192.168.1.20"), address);
    EXPECT_EQ(parse_ipv4(ipv4_text(0xFFFFFFFF)), 0xFFFFFFFFU);
    for (const char* wrong :
         {"", "192.168.1", "192.168.1.256", "192.168.01.20", "192.168.1.20 ", "a.b.c.d", "1.2.3.4.5"}) {
        EXPECT_FALSE(parse_ipv4(wrong).has_value()) << wrong;
    }
    EXPECT_EQ((LocalInterface{address, 0xFFFFFF00}.broadcast()), 0xC0A801FFU);
}

/// A socket with a port of its own gets a message, and knows who sent it.
TEST(DatagramSocket, OpenPort) {
    const auto to = DatagramSocket::open_port(0);
    const auto from = DatagramSocket::open_port(0);
    ASSERT_TRUE(to.ok()) << to.error().message;
    ASSERT_TRUE(from.ok()) << from.error().message;
    ASSERT_NE(to.value().port(), 0);
    const std::array<u8, 3> data{1, 2, 3};
    ASSERT_TRUE(from.value().send({0x7F000001, to.value().port()}, data));
    DatagramSocket::wait({&to.value(), 1}, milliseconds(2000));
    std::array<u8, 16> buffer{};
    Endpoint sender;
    const auto got = to.value().receive(buffer, sender);
    EXPECT_TRUE(std::ranges::equal(got, data));
    EXPECT_EQ(sender.port, from.value().port());
}

}  // namespace
}  // namespace dc::net

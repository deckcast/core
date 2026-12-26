// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "dns_message.hpp"

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

namespace dc::net::detail {
namespace {

/// A reply with each type of record.
DnsMessage sample() {
    DnsMessage m;
    m.id = 0x1234;
    m.reply = true;
    m.questions = {{dns_name("_deckcast._tcp.local"), DnsType::ptr}};
    const DnsName name{"Vox on BAR.PC", "_deckcast", "_tcp", "local"};
    m.answers = {{.name = dns_name("_deckcast._tcp.local"), .ttl = 4500, .target = name, .texts = {}}};
    m.additional = {
        {.name = name,
         .type = DnsType::srv,
         .flush = true,
         .ttl = 120,
         .target = dns_name("bar-pc.local"),
         .port = 8650,
         .texts = {}},
        {.name = name, .type = DnsType::txt, .ttl = 4500, .texts = {"v=1", "product=vox"}},
        {.name = dns_name("bar-pc.local"), .type = DnsType::a, .ttl = 120, .texts = {}, .address = 0xC0A80114}};
    return m;
}

/// A message comes back as it was written. A part of a name can have a dot.
TEST(DnsMessage, WriteAndRead) {
    const auto bytes = write_dns(sample());
    ASSERT_TRUE(bytes.ok()) << bytes.error().message;
    const auto read = read_dns(bytes.value());
    ASSERT_TRUE(read.ok()) << read.error().message;
    const DnsMessage& m = read.value();
    EXPECT_EQ(m.id, 0x1234);
    EXPECT_TRUE(m.reply);
    EXPECT_EQ(m.questions.at(0).name, dns_name("_deckcast._tcp.local"));
    EXPECT_EQ(m.answers.at(0).target.at(0), "Vox on BAR.PC");
    EXPECT_EQ(m.answers.at(0).ttl, 4500U);
    EXPECT_FALSE(m.answers.at(0).flush);
    EXPECT_TRUE(m.additional.at(0).flush);
    EXPECT_EQ(m.additional.at(0).port, 8650);
    EXPECT_EQ(m.additional.at(0).target, dns_name("bar-pc.local"));
    EXPECT_EQ(m.additional.at(1).texts, (std::vector<std::string>{"v=1", "product=vox"}));
    EXPECT_EQ(m.additional.at(2).address, 0xC0A80114U);
}

/// Other programs write a name one time and point to it later.
TEST(DnsMessage, PointersInNames) {
    // One PTR record: "_a.local" to "x._a.local", with a pointer to the first name.
    std::vector<u8> bytes{0,   0,   0x84, 0, 0, 0,  0, 1, 0, 0, 0, 0, 2, '_', 'a', 5,   'l',  'o',
                          'c', 'a', 'l',  0, 0, 12, 0, 1, 0, 0, 0, 9, 0, 4,   1,   'x', 0xC0, 12};
    const auto read = read_dns(bytes);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().answers.at(0).target, (DnsName{"x", "_a", "local"}));
    // A pointer to itself or forward would never end.
    for (const u8 to : {u8{34}, u8{35}, u8{200}}) {
        bytes.back() = to;
        EXPECT_FALSE(read_dns(bytes).ok()) << int{to};
    }
}

/// A name that DNS cannot carry gives an error.
TEST(DnsMessage, NamesOutsideTheLimits) {
    DnsMessage m;
    m.questions = {{{std::string(63, 'a')}, DnsType::a}};
    EXPECT_TRUE(write_dns(m).ok());
    for (const DnsName& wrong : {DnsName{std::string(64, 'a')}, DnsName{""}, DnsName(5, std::string(60, 'a'))}) {
        m.questions[0].name = wrong;
        EXPECT_FALSE(write_dns(m).ok());
    }
    m.questions.clear();
    m.answers = {{.name = {"a"}, .type = DnsType::txt, .texts = {std::string(256, 'x')}}};
    EXPECT_FALSE(write_dns(m).ok());
}

/// Each cut and each changed byte gives an error or a message, and never a read outside the bytes (see the asan job).
TEST(DnsMessage, DamagedMessages) {
    const auto good = write_dns(sample()).value();
    for (usize size = 0; size < good.size(); ++size) {
        // A new vector, so that the sanitizer sees a read after its end.
        const std::vector<u8> cut(good.begin(), good.begin() + static_cast<ssize>(size));
        EXPECT_FALSE(read_dns(cut).ok()) << size;
    }
    std::mt19937 random(1);  // NOLINT(cert-msc51-cpp): the test must do the same each time.
    for (int i = 0; i < 20000; ++i) {
        std::vector<u8> bad = good;
        for (int n = 0; n < 3; ++n) {
            bad[random() % bad.size()] = static_cast<u8>(random());
        }
        (void)read_dns(bad);
    }
}

/// Large and small letters are equal in names.
TEST(DnsMessage, SameName) {
    EXPECT_TRUE(same_name(dns_name("Bar-PC.local"), dns_name("bar-pc.LOCAL")));
    EXPECT_FALSE(same_name(dns_name("bar.local"), dns_name("bar")));
}

}  // namespace
}  // namespace dc::net::detail

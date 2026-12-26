// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The messages of DNS (RFC 1035), with the parts that the search on the local network needs (RFC 6762 and RFC 6763).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::net::detail {

/// The parts of a name, for example {"_deckcast", "_tcp", "local"}. A part can contain spaces and dots.
using DnsName = std::vector<std::string>;

/// Splits a name at its dots. Use it only for names whose parts have no dots.
[[nodiscard]] DnsName dns_name(std::string_view text);

/// Compares two names. Large and small letters are equal.
[[nodiscard]] bool same_name(const DnsName& a, const DnsName& b) noexcept;

/// The types of the records.
enum class DnsType : u16 { a = 1, ptr = 12, txt = 16, srv = 33, any = 255 };

/// A question.
struct DnsQuestion {
    DnsName name;                ///< The name.
    DnsType type{DnsType::ptr};  ///< The type of the records that the caller wants.
};

/// A record. Its type tells which of the last members have a value.
struct DnsRecord {
    DnsName name;                    ///< What the record is about.
    DnsType type{DnsType::ptr};      ///< The type. A different type than those of DnsType has no data.
    bool flush{false};               ///< The record replaces all older ones of its name and type.
    u32 ttl{0};                      ///< How long the record is valid, in seconds.
    DnsName target{};                ///< PTR and SRV: the other name.
    u16 port{0};                     ///< SRV: the port.
    std::vector<std::string> texts;  ///< TXT: the texts.
    u32 address{0};                  ///< A: the IPv4 address, with its first byte in the highest bits.
};

/// A complete message.
struct DnsMessage {
    u16 id{0};                           ///< The number that connects a reply with its query.
    bool reply{false};                   ///< The message is a reply.
    std::vector<DnsQuestion> questions;  ///< The questions.
    std::vector<DnsRecord> answers;      ///< The answers.
    std::vector<DnsRecord> additional;   ///< More records that the caller probably needs next.
};

/// Writes a message. Gives ErrorCode::invalid_argument when a name or a text is too long.
[[nodiscard]] Result<std::vector<u8>> write_dns(const DnsMessage& message);

/// Reads a message from the network. The function accepts all bytes, and gives ErrorCode::parse when the message is not
/// correct. The authority records are not kept.
[[nodiscard]] Result<DnsMessage> read_dns(std::span<const u8> bytes);

}  // namespace dc::net::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DNS records of a service, and the rules for the answers. It has no network, so the tests can check it alone.

#include <deckcast/net/local_service.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dns_message.hpp"

namespace dc::net::detail {

/// Makes the records of one service.
class ServiceRecords {
public:
    /// Splits the names of the service.
    explicit ServiceRecords(const LocalService& service);

    /// Answers a query that arrived on an interface with an address. Gives no value when the query does not ask for
    /// this service. direct is for a caller that uses a normal port: the answer goes only to this caller (RFC
    /// 6762, 6.7).
    [[nodiscard]] std::optional<DnsMessage> answer(const DnsMessage& query, u32 address, bool direct) const;

    /// Makes the message that tells about the service with no query. alive is false at the end of the service.
    [[nodiscard]] DnsMessage announcement(u32 address, bool alive) const;

private:
    /// Makes the record with the address of this computer.
    [[nodiscard]] DnsRecord address_record(u32 address) const;

    DnsName host_;
    DnsRecord pointer_;  ///< From the type to the name of the service.
    DnsRecord place_;    ///< From the name to the computer and the port.
    DnsRecord texts_;    ///< From the name to the values.
    DnsRecord type_;     ///< From the list of all types to this type.
};

/// Collects the records of the replies, and joins them to services.
class ServiceCollector {
public:
    /// Searches for a type, for example "_deckcast._tcp".
    explicit ServiceCollector(std::string_view type);

    /// Gives the query.
    [[nodiscard]] DnsMessage query() const;

    /// Adds the services of a reply. sender is the address of the computer that sent it.
    void add(const DnsMessage& reply, u32 sender);

    /// Gives the services in the order of their names.
    [[nodiscard]] std::vector<LocalService> services() const;

private:
    DnsName type_;
    std::map<std::string, LocalService> found_;
};

}  // namespace dc::net::detail

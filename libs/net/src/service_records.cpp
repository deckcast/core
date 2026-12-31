// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "service_records.hpp"

#include <deckcast/net/datagram_socket.hpp>

#include <algorithm>
#include <utility>

namespace dc::net::detail {

namespace {

/// How long the records are valid, from RFC 6762, section 10: records with the name of a computer, and all others.
constexpr u32 host_ttl = 120;
constexpr u32 other_ttl = 4500;
/// The longest time in a direct answer, because that caller does not see later changes.
constexpr u32 direct_ttl = 10;
/// The most services that a search keeps, because each computer on the network can send answers.
constexpr usize max_services = 64;

/// Adds the last part of all names of the local network.
DnsName local(DnsName name) {
    name.emplace_back("local");
    return name;
}

/// Tells if a record answers a question.
bool answers(const DnsRecord& record, const DnsQuestion& question) {
    return (question.type == record.type || question.type == DnsType::any) && same_name(record.name, question.name);
}

/// Finds the first record with a name and a type.
const DnsRecord* find_record(const std::vector<DnsRecord>& records, const DnsName& name, DnsType type) {
    const auto it = std::ranges::find_if(
        records, [&](const DnsRecord& r) { return r.type == type && r.ttl > 0 && same_name(r.name, name); });
    return it == records.end() ? nullptr : &*it;
}

}  // namespace

/// Only the pointers are not unique: other services of the type have records with the same name.
ServiceRecords::ServiceRecords(const LocalService& service) : host_(local({service.host})) {
    const DnsName type = local(dns_name(service.type));
    DnsName name = type;
    name.insert(name.begin(), service.name);
    pointer_ = {.name = type, .type = DnsType::ptr, .ttl = other_ttl, .target = name, .texts = {}};
    place_ = {.name = name,
              .type = DnsType::srv,
              .flush = true,
              .ttl = host_ttl,
              .target = host_,
              .port = service.port,
              .texts = {}};
    texts_ = {.name = name, .type = DnsType::txt, .flush = true, .ttl = other_ttl, .texts = {}};
    for (const auto& [key, value] : service.texts) {
        texts_.texts.push_back(key + "=" + value);
    }
    type_ = {.name = dns_name("_services._dns-sd._udp.local"),
             .type = DnsType::ptr,
             .ttl = other_ttl,
             .target = type,
             .texts = {}};
}

/// Uses the address of the interface, so that the caller can reach it.
DnsRecord ServiceRecords::address_record(u32 address) const {
    return {.name = host_, .type = DnsType::a, .flush = true, .ttl = host_ttl, .texts = {}, .address = address};
}

/// A caller that asks for the type gets all the records, so that one query is sufficient.
std::optional<DnsMessage> ServiceRecords::answer(const DnsMessage& query, u32 address, bool direct) const {
    if (query.reply) {
        return std::nullopt;
    }
    const DnsRecord place = address_record(address);
    DnsMessage out;
    out.reply = true;
    for (const DnsQuestion& question : query.questions) {
        for (const DnsRecord* record : {&pointer_, &place_, &texts_, &place, &type_}) {
            // The caller sends the pointers that it knows. They need no new answer in the first half of their time.
            const bool known = std::ranges::any_of(query.answers, [record](const DnsRecord& r) {
                return r.type == record->type && r.ttl >= record->ttl / 2 && !record->target.empty() &&
                       same_name(r.name, record->name) && same_name(r.target, record->target);
            });
            if (answers(*record, question) && !known) {
                out.answers.push_back(*record);
            }
        }
    }
    if (out.answers.empty()) {
        return std::nullopt;
    }
    if (out.answers.front().type != DnsType::a && out.answers.front().name != type_.name) {
        out.additional = {place_, texts_, place};
    }
    if (direct) {
        out.id = query.id;
        out.questions = query.questions;
        for (auto* records : {&out.answers, &out.additional}) {
            for (DnsRecord& record : *records) {
                record.flush = false;
                record.ttl = std::min(record.ttl, direct_ttl);
            }
        }
    }
    return out;
}

/// A time of 0 removes the records from the other computers.
DnsMessage ServiceRecords::announcement(u32 address, bool alive) const {
    DnsMessage out;
    out.reply = true;
    out.answers = {pointer_, place_, texts_, address_record(address)};
    if (!alive) {
        for (DnsRecord& record : out.answers) {
            record.ttl = 0;
        }
    }
    return out;
}

/// Keeps the complete name of the type.
ServiceCollector::ServiceCollector(std::string_view type) : type_(local(dns_name(type))) {}

/// Asks for the pointers of the type.
DnsMessage ServiceCollector::query() const {
    DnsMessage out;
    out.questions.push_back({type_, DnsType::ptr});
    return out;
}

/// A direct answer has all the records in one message. The address of the sender has priority when the computer has
/// more than one, because the answer came that way.
void ServiceCollector::add(const DnsMessage& reply, u32 sender) {
    if (!reply.reply) {
        return;
    }
    std::vector<DnsRecord> all = reply.answers;
    all.insert(all.end(), reply.additional.begin(), reply.additional.end());
    for (const DnsRecord& pointer : all) {
        const bool usable = pointer.type == DnsType::ptr && same_name(pointer.name, type_) &&
                            pointer.target.size() == type_.size() + 1 && pointer.ttl > 0;
        const DnsRecord* place = usable ? find_record(all, pointer.target, DnsType::srv) : nullptr;
        if (place == nullptr || place->target.empty()) {
            continue;
        }
        LocalService service;
        service.name = pointer.target.front();
        if (found_.contains(service.name) || found_.size() >= max_services) {
            continue;
        }
        service.type = type_.front();
        for (usize i = 1; i + 1 < type_.size(); ++i) {
            service.type += "." + type_[i];
        }
        service.host = place->target.front();
        service.port = place->port;
        if (const DnsRecord* texts = find_record(all, pointer.target, DnsType::txt)) {
            for (const std::string& text : texts->texts) {
                const usize split = std::min(text.find('='), text.size());
                service.texts.emplace_back(text.substr(0, split), text.substr(std::min(split + 1, text.size())));
            }
        }
        const DnsRecord* address = find_record(all, place->target, DnsType::a);
        const bool from_sender = address == nullptr || std::ranges::any_of(all, [&](const DnsRecord& r) {
                                     return r.type == DnsType::a && r.address == sender;
                                 });
        service.address = ipv4_text(from_sender ? sender : address->address);
        found_.emplace(service.name, std::move(service));
    }
}

/// Copies the values of the map.
std::vector<LocalService> ServiceCollector::services() const {
    std::vector<LocalService> out;
    for (const auto& [name, service] : found_) {
        out.push_back(service);
    }
    return out;
}

}  // namespace dc::net::detail

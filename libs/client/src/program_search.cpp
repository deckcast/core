// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/program_search.hpp>

#include <utility>

namespace dc::client {

/// The start of the key makes the host name unique on the network.
net::LocalService to_service(const ProgramInfo& program, u16 port) {
    net::LocalService service;
    service.name = program.name;
    service.type = program_service_type;
    service.host = "deckcast-" + program.server_key.substr(0, 12);
    service.port = port;
    service.texts = {{"product", program.product}, {"key", program.server_key}};
    return service;
}

/// Leaves out the services with no key, because a screen cannot use them.
std::vector<ProgramInfo> find_programs(std::chrono::milliseconds time, const std::atomic<bool>* stop,
                                       const net::LocalNetwork& network) {
    std::vector<ProgramInfo> programs;
    for (const net::LocalService& service : net::find_local_services(program_service_type, time, stop, network)) {
        ProgramInfo program{service.name, service.text("product"), service.text("key"),
                            "https://" + service.address + ":" + std::to_string(service.port)};
        if (!program.server_key.empty()) {
            programs.push_back(std::move(program));
        }
    }
    return programs;
}

}  // namespace dc::client

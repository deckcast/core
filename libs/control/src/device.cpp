// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/device.hpp>

#include <deckcast/base/types.hpp>

#include <cctype>

namespace dc::control {

namespace {

/// Gives the lower-case form of ASCII text.
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Removes the spaces at the end of text.
void trim_end(std::string& text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.pop_back();
    }
}

}  // namespace

/// Removes the direction words at the end of a port name.
std::string device_name(std::string_view port_name) {
    std::string name(port_name);
    trim_end(name);
    for (const char* suffix : {" input", " output", " in", " out"}) {
        const std::string_view s(suffix);
        if (name.size() > s.size() && lower(std::string_view(name).substr(name.size() - s.size())) == s) {
            name.erase(name.size() - s.size());
            trim_end(name);
            break;
        }
    }
    return name;
}

/// Finds the output of the same device as an input: the same name first, then the same device name.
int find_paired_output(const MidiPort& input, std::span<const MidiPort> ports) {
    for (usize i = 0; i < ports.size(); ++i) {
        if (ports[i].direction == PortDirection::output && ports[i].name == input.name) {
            return static_cast<int>(i);
        }
    }
    const auto wanted = lower(device_name(input.name));
    for (usize i = 0; i < ports.size(); ++i) {
        if (ports[i].direction == PortDirection::output && lower(device_name(ports[i].name)) == wanted) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/// Tells if a port is a port of the system that is not a controller.
bool is_system_port(std::string_view port_name) noexcept {
    try {
        const auto name = lower(port_name);
        return name.find("midi through") != std::string::npos ||
               name.find("microsoft gs wavetable") != std::string::npos;
    } catch (...) {
        return false;
    }
}

}  // namespace dc::control

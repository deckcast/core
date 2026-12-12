// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// MIDI devices: the ports of the system, and connections that read and write their bytes.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The direction of a MIDI port.
enum class PortDirection : u8 {
    input,   ///< The application reads from the port.
    output,  ///< The application writes to the port.
};

/// One MIDI port of the system.
struct MidiPort {
    std::string id;    ///< The identifier of the port in its back end. It is stable while the device is connected.
    std::string name;  ///< The name of the device or the port, for people and for presets.
    PortDirection direction{PortDirection::input};  ///< Input or output.

    /// Compares two ports.
    friend bool operator==(const MidiPort&, const MidiPort&) = default;
};

/// Receives the bytes of an input port. The back end calls it on its own thread. The bytes are a
/// part of the MIDI stream: a message can be split between two calls.
using MidiReceiver = std::function<void(std::span<const u8> bytes)>;

/// An open port. Destroy it to close the port. Destroying an input connection waits until the
/// receiver is not running.
class MidiConnection {
public:
    /// Closes the port.
    virtual ~MidiConnection() = default;

    /// Writes bytes to an output port. The bytes must be complete MIDI messages. Gives io when the
    /// device was removed, and unsupported for an input port.
    virtual Result<void> send(std::span<const u8> bytes) = 0;

    /// Tells if the connection still works. It is false after the device was removed.
    [[nodiscard]] virtual bool alive() const noexcept = 0;
};

/// The MIDI ports of a system. The tests use a back end in memory.
class MidiBackend {
public:
    /// Releases the back end. Close its connections first.
    virtual ~MidiBackend() = default;

    /// Gives the ports that are connected now.
    [[nodiscard]] virtual Result<std::vector<MidiPort>> ports() = 0;

    /// Opens an input port. The receiver gets the bytes until the connection is destroyed.
    [[nodiscard]] virtual Result<std::unique_ptr<MidiConnection>> open_input(const MidiPort& port,
                                                                             MidiReceiver receiver) = 0;

    /// Opens an output port.
    [[nodiscard]] virtual Result<std::unique_ptr<MidiConnection>> open_output(const MidiPort& port) = 0;
};

/// Gives the MIDI back end of the operating system: ALSA raw MIDI on Linux, Core MIDI on macOS and
/// the Windows multimedia API on Windows. On other systems, ports() gives unsupported.
[[nodiscard]] std::unique_ptr<MidiBackend> make_system_backend();

/// Gives the name of a device without the words that tell the direction of a port, for example
/// "DJ Controller MIDI In" gives "DJ Controller MIDI". It removes " input", " output", " in" and
/// " out" at the end, without case, and the spaces at the end.
[[nodiscard]] std::string device_name(std::string_view port_name);

/// Gives the output port of the same device as an input port, or -1. An output with the same name
/// wins, then an output with the same device_name().
[[nodiscard]] int find_paired_output(const MidiPort& input, std::span<const MidiPort> ports);

/// Tells if a port is a port of the system that is not a controller: "Midi Through" on Linux, and
/// "Microsoft GS Wavetable Synth" on Windows.
[[nodiscard]] bool is_system_port(std::string_view port_name) noexcept;

}  // namespace dc::control

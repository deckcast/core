// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// USB DMX interfaces that use the messages of the ENTTEC DMX USB Pro: the messages and the light port.

#include <deckcast/control/dmx.hpp>
#include <deckcast/control/serial.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::control {

/// The labels of the messages that core uses.
enum class UsbDmxLabel : u8 {
    parameters = 3,  ///< Asks for the parameters of the interface, and the answer.
    send_dmx = 6,    ///< Sends a frame. The interface repeats it until the next one.
};

/// The highest number of data bytes in a message.
inline constexpr usize usb_dmx_max_data = 600;

/// One message from an interface.
struct UsbDmxMessage {
    u8 label{0};           ///< The label. An interface can also send labels that UsbDmxLabel does not have.
    std::vector<u8> data;  ///< The data.
};

/// Writes a message with a label and at most usb_dmx_max_data bytes into out. It replaces the content of out.
void write_usb_dmx(UsbDmxLabel label, std::span<const u8> data, std::vector<u8>& out);

/// Writes the message that sends a frame into out. It replaces the content of out.
void write_usb_dmx_frame(const DmxFrame& frame, std::vector<u8>& out);

/// Finds the messages in the bytes from an interface. It skips bytes that are not a message.
class UsbDmxReader {
public:
    /// Adds bytes, in parts of any size.
    void feed(std::span<const u8> bytes);
    /// Takes the next complete message, or gives no value when more bytes are necessary.
    [[nodiscard]] std::optional<UsbDmxMessage> next();

private:
    std::vector<u8> bytes_;  // The bytes that next() did not take.
};

/// Makes a light port for a USB interface. path is a path of SerialBackend::ports(), or empty to find the interface.
/// The search asks only the ports of the USB chip that these interfaces have, and uses the first port that answers. The
/// port sends one universe.
[[nodiscard]] std::unique_ptr<LightPort> make_usb_dmx_port(
    std::string path = {}, std::unique_ptr<SerialBackend> backend = make_system_serial_backend());

}  // namespace dc::control

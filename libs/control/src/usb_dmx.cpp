// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/usb_dmx.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace dc::control {

namespace {

using std::chrono::milliseconds;

constexpr u8 message_start = 0x7E;
constexpr u8 message_end = 0xE7;
/// The bytes before the data: the start, the label and the length.
constexpr usize head_bytes = 4;

/// The USB chip of the interfaces. Many other devices have the same chip, so the port also asks for the parameters.
constexpr UsbIds interface_chip{0x0403, 0x6001};

/// How long the port waits for the answer of an interface.
constexpr milliseconds answer_time{400};

/// Writes the bytes before the data.
void write_head(UsbDmxLabel label, usize data_bytes, std::vector<u8>& out) {
    out.assign({message_start, static_cast<u8>(label), static_cast<u8>(data_bytes & 0xFFU),
                static_cast<u8>(data_bytes >> 8U)});
}

/// The light port of one interface.
class UsbDmxPort final : public LightPort {
public:
    /// Uses the port with this path, or finds one when the path is empty.
    UsbDmxPort(std::string path, std::unique_ptr<SerialBackend> backend)
        : path_(std::move(path)), backend_(std::move(backend)) {}

    /// Gives the name for the user.
    [[nodiscard]] std::string name() const override { return "USB DMX"; }

    /// Opens the first port that answers as a DMX interface. A port of a different device is asked only one time while
    /// it is connected, so that the search does not disturb the device again and again.
    Result<void> open(usize /*universes*/) override {
        const auto ports = backend_->ports();
        if (!ports) {
            return ports.error();
        }
        std::erase_if(others_, [&](const SerialPortInfo& other) {
            return std::ranges::find(ports.value(), other) == ports.value().end();
        });
        Error error{ErrorCode::not_found, path_.empty() ? "No USB DMX interface is connected."
                                                        : "The serial port " + path_ + " is not connected."};
        for (const SerialPortInfo& port : ports.value()) {
            const bool asked_before = std::ranges::find(others_, port) != others_.end();
            if (path_.empty() ? port.usb != interface_chip || asked_before : port.path != path_) {
                continue;
            }
            const auto answered = connect(port);
            if (answered) {
                return {};
            }
            error = answered.error();
            if (error.code == ErrorCode::unsupported && path_.empty()) {
                others_.push_back(port);
                // The text of the last device stays, because the user can have this device for the lights.
                other_message_ = error.message;
            }
        }
        if (error.code == ErrorCode::not_found && !others_.empty()) {
            error.message = other_message_;
        }
        return error;
    }

    /// Drops the bytes that came. A removed interface gives an error here.
    Result<void> poll(s64 /*now_ms*/) override {
        std::array<u8, 256> buffer;
        while (true) {
            const auto got = connection_->read(buffer, milliseconds(0));
            if (!got) {
                return got.error();
            }
            if (got.value() < buffer.size()) {
                return {};
            }
        }
    }

    /// Sends the first universe.
    Result<void> send(std::span<const DmxFrame> universes) override {
        write_usb_dmx_frame(universes.front(), message_);
        return connection_->write(message_);
    }

    /// The interface continues to repeat its last frame.
    void close() noexcept override {
        connection_.reset();
        devices_.names.clear();
    }

private:
    /// Opens a port and asks for the parameters. Gives unsupported when the device does not answer.
    Result<void> connect(const SerialPortInfo& port) {
        auto connection = backend_->open(port.path);
        if (!connection) {
            return connection.error();
        }
        write_usb_dmx(UsbDmxLabel::parameters, std::array<u8, 2>{0, 0}, message_);
        if (const auto asked = connection.value()->write(message_); !asked) {
            return asked.error();
        }
        UsbDmxReader reader;
        std::array<u8, 256> buffer;
        const auto end = std::chrono::steady_clock::now() + answer_time;
        while (true) {
            const auto left = std::chrono::duration_cast<milliseconds>(end - std::chrono::steady_clock::now());
            if (left.count() <= 0) {
                return Error{ErrorCode::unsupported,
                             port.name + " (" + port.path + ") does not answer as a DMX USB Pro interface."};
            }
            const auto got = connection.value()->read(buffer, left);
            if (!got) {
                return got.error();
            }
            reader.feed(std::span(buffer).first(got.value()));
            while (const auto message = reader.next()) {
                if (message->label == static_cast<u8>(UsbDmxLabel::parameters)) {
                    connection_ = std::move(connection).value();
                    devices_.names = {port.name == port.path ? port.path : port.name + " (" + port.path + ")"};
                    return {};
                }
            }
        }
    }

    const std::string path_;
    const std::unique_ptr<SerialBackend> backend_;
    std::unique_ptr<SerialConnection> connection_;
    std::vector<SerialPortInfo> others_;  // The ports of the same chip that did not answer.
    std::string other_message_;           // Why the last one of them is not usable.
    std::vector<u8> message_;             // The message that goes out. The port keeps the memory.
};

}  // namespace

/// Adds the data and the end.
void write_usb_dmx(UsbDmxLabel label, std::span<const u8> data, std::vector<u8>& out) {
    data = data.first(std::min(data.size(), usb_dmx_max_data));
    write_head(label, data.size(), out);
    out.insert(out.end(), data.begin(), data.end());
    out.push_back(message_end);
}

/// A 0 before the values is the start code of DMX for light values.
void write_usb_dmx_frame(const DmxFrame& frame, std::vector<u8>& out) {
    write_head(UsbDmxLabel::send_dmx, frame.size() + 1, out);
    out.push_back(0);
    out.insert(out.end(), frame.begin(), frame.end());
    out.push_back(message_end);
}

/// Keeps the bytes for next().
void UsbDmxReader::feed(std::span<const u8> bytes) {
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
}

/// Looks for a start byte with a possible length and the end byte in the correct place. A false start byte is skipped.
std::optional<UsbDmxMessage> UsbDmxReader::next() {
    while (true) {
        bytes_.erase(bytes_.begin(), std::ranges::find(bytes_, message_start));
        if (bytes_.size() < head_bytes) {
            return std::nullopt;
        }
        const usize length = bytes_[2] | (static_cast<usize>(bytes_[3]) << 8U);
        const usize total = head_bytes + length + 1;
        const bool possible = length <= usb_dmx_max_data;
        if (possible && bytes_.size() < total) {
            return std::nullopt;
        }
        if (possible && bytes_[total - 1] == message_end) {
            const auto first = bytes_.begin() + static_cast<ssize>(head_bytes);
            UsbDmxMessage out{bytes_[1], {first, first + static_cast<ssize>(length)}};
            bytes_.erase(bytes_.begin(), bytes_.begin() + static_cast<ssize>(total));
            return out;
        }
        bytes_.erase(bytes_.begin());
    }
}

/// Hides the class of the port.
std::unique_ptr<LightPort> make_usb_dmx_port(std::string path, std::unique_ptr<SerialBackend> backend) {
    return std::make_unique<UsbDmxPort>(std::move(path), std::move(backend));
}

}  // namespace dc::control

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/usb_dmx.hpp>

#include <gtest/gtest.h>

#include <algorithm>

namespace dc::control {
namespace {

/// The answer of an interface with firmware 1.44: break time 9, mark time 1, 40 frames each second.
const std::vector<u8> parameters_answer{0x7E, 3, 5, 0, 44, 1, 9, 1, 40, 0xE7};

/// One serial device in memory.
struct FakeDevice {
    SerialPortInfo info;
    std::vector<u8> answer;     // What the device sends after a question.
    std::vector<u8> written;    // What the device got.
    std::vector<u8> to_read{};  // What waits for the program.
    int opened{0};
    bool busy{false};
    bool removed{false};
};

/// The serial ports of the test.
using Devices = std::vector<FakeDevice>;

/// A connection to a FakeDevice.
class FakeConnection final : public SerialConnection {
public:
    /// Uses a device of the test.
    explicit FakeConnection(FakeDevice& device) : device_(device) {}
    /// Keeps the bytes and lets the device answer.
    Result<void> write(std::span<const u8> bytes) override {
        device_.written.assign(bytes.begin(), bytes.end());
        if (bytes[1] == 3) {
            device_.to_read = device_.answer;
        }
        return {};
    }
    /// Gives the bytes of the device. It does not wait.
    Result<usize> read(std::span<u8> buffer, std::chrono::milliseconds /*time*/) override {
        if (device_.removed) {
            return Error{ErrorCode::io, "Removed."};
        }
        const usize n = std::min(buffer.size(), device_.to_read.size());
        std::copy_n(device_.to_read.begin(), n, buffer.begin());
        device_.to_read.erase(device_.to_read.begin(), device_.to_read.begin() + static_cast<ssize>(n));
        return n;
    }

private:
    FakeDevice& device_;
};

/// The serial ports in memory.
class FakeSerial final : public SerialBackend {
public:
    /// Uses the devices of the test.
    explicit FakeSerial(Devices& devices) : devices_(devices) {}
    /// Gives the devices that are not removed.
    Result<std::vector<SerialPortInfo>> ports() override {
        std::vector<SerialPortInfo> out;
        for (const FakeDevice& d : devices_) {
            if (!d.removed) {
                out.push_back(d.info);
            }
        }
        return out;
    }
    /// Opens a device with a path.
    Result<std::unique_ptr<SerialConnection>> open(const std::string& path) override {
        FakeDevice& device = *std::ranges::find(devices_, path, [](const FakeDevice& d) { return d.info.path; });
        ++device.opened;
        if (device.busy) {
            return Error{ErrorCode::conflict, "Busy."};
        }
        return std::unique_ptr<SerialConnection>(std::make_unique<FakeConnection>(device));
    }

private:
    Devices& devices_;
};

/// The messages have the bytes that the specification gives.
TEST(UsbDmx, Messages) {
    std::vector<u8> out;
    write_usb_dmx(UsbDmxLabel::parameters, std::array<u8, 2>{0, 0}, out);
    EXPECT_EQ(out, (std::vector<u8>{0x7E, 3, 2, 0, 0, 0, 0xE7}));

    DmxFrame frame{};
    frame[0] = 0x7E;
    frame[511] = 0xE7;
    write_usb_dmx_frame(frame, out);
    ASSERT_EQ(out.size(), 518U);
    EXPECT_EQ((std::vector<u8>{out.begin(), out.begin() + 6}), (std::vector<u8>{0x7E, 6, 0x01, 0x02, 0, 0x7E}));
    EXPECT_EQ(out[516], 0xE7);
    EXPECT_EQ(out[517], 0xE7);

    write_usb_dmx(UsbDmxLabel::parameters, std::vector<u8>(700, 1), out);
    EXPECT_EQ(out.size(), usb_dmx_max_data + 5);
}

/// The reader takes messages in parts, and skips bytes that are not a message.
TEST(UsbDmx, Reader) {
    UsbDmxReader reader;
    // Noise, a false start with a length that is too high, and a false start with no end byte.
    std::vector<u8> bytes{1, 2, 0x7E, 9, 0xFF, 0xFF, 0x7E, 5, 1, 0, 8, 8};
    bytes.insert(bytes.end(), parameters_answer.begin(), parameters_answer.end());
    bytes.insert(bytes.end(), {0x7E, 10, 0, 0, 0xE7, 0x7E});
    std::vector<UsbDmxMessage> found;
    for (const u8 byte : bytes) {
        reader.feed({&byte, 1});
        while (auto message = reader.next()) {
            found.push_back(std::move(*message));
        }
    }
    ASSERT_EQ(found.size(), 2U);
    EXPECT_EQ(found[0].label, 3);
    EXPECT_EQ(found[0].data, (std::vector<u8>{44, 1, 9, 1, 40}));
    EXPECT_EQ(found[1].label, 10);
    EXPECT_TRUE(found[1].data.empty());
}

/// The numbers of a USB device come from the text of Windows.
TEST(UsbDmx, HardwareId) {
    EXPECT_EQ(parse_hardware_id("FTDIBUS\\COMPORT&VID_0403&PID_6001"), (UsbIds{0x0403, 0x6001}));
    EXPECT_EQ(parse_hardware_id("USB\\VID_2341&PID_004a&REV_0100"), (UsbIds{0x2341, 0x004A}));
    EXPECT_EQ(parse_hardware_id("ACPI\\PNP0501"), UsbIds{});
    EXPECT_EQ(parse_hardware_id("USB\\VID_"), UsbIds{});
}

/// The port finds the interface, asks other devices with the same chip only one time, and does not touch other chips.
TEST(UsbDmx, Search) {
    const UsbIds chip{0x0403, 0x6001};
    Devices devices{{{"COM1", "COM1", {}}, {}, {}}, {{"COM3", "Printer", chip}, {}, {}}};
    const auto port = make_usb_dmx_port({}, std::make_unique<FakeSerial>(devices));
    for (int i = 0; i < 2; ++i) {
        const auto opened = port->open(1);
        ASSERT_FALSE(opened.ok());
        EXPECT_EQ(opened.error().message, "Printer (COM3) does not answer as a DMX USB Pro interface.");
    }
    EXPECT_EQ(devices[0].opened, 0);
    EXPECT_EQ(devices[1].opened, 1);

    devices.push_back({{"COM4", "DMX USB PRO", chip}, parameters_answer, {}});
    devices[2].busy = true;
    EXPECT_EQ(port->open(1).error().message, "Busy.");
    devices[2].busy = false;
    ASSERT_TRUE(port->open(1).ok());
    ASSERT_TRUE(port->poll(0).ok());
    EXPECT_EQ(port->devices().names, std::vector<std::string>{"DMX USB PRO (COM4)"});
    DmxFrame frame{};
    frame[1] = 200;
    ASSERT_TRUE(port->send({&frame, 1}).ok());
    ASSERT_EQ(devices[2].written.size(), 518U);
    EXPECT_EQ(devices[2].written[6], 200);

    devices[2].removed = true;
    EXPECT_FALSE(port->poll(0).ok());
    port->close();
    EXPECT_TRUE(port->devices().names.empty());
}

/// The user can select a port with a different chip, and then the port asks it each time.
TEST(UsbDmx, SelectedPort) {
    Devices devices{{{"COM5", "Clone", {0x1A86, 0x7523}}, {}, {}}};
    const auto port = make_usb_dmx_port("COM5", std::make_unique<FakeSerial>(devices));
    EXPECT_FALSE(port->open(1).ok());
    devices[0].answer = parameters_answer;
    EXPECT_TRUE(port->open(1).ok());
    EXPECT_EQ(devices[0].opened, 2);

    const auto wrong = make_usb_dmx_port("COM9", std::make_unique<FakeSerial>(devices));
    EXPECT_EQ(wrong->open(1).error().message, "The serial port COM9 is not connected.");
    const auto none = make_usb_dmx_port({}, std::make_unique<FakeSerial>(devices));
    EXPECT_EQ(none->open(1).error().message, "No USB DMX interface is connected.");
}

}  // namespace
}  // namespace dc::control

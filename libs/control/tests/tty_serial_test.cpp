// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/usb_dmx.hpp>

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <thread>

#include "platform/linux/tty_serial.hpp"

namespace dc::control {
namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

/// A folder for the test, with the device information of a USB interface and a pseudo-terminal as the device.
class TtySerialTest : public ::testing::Test {
protected:
    /// Makes the folders as Linux has them.
    void SetUp() override {
        root_ = fs::temp_directory_path() / ("dc_tty_test_" + std::to_string(::getpid()));
        const fs::path usb = root_ / "devices/usb1/1-1";
        fs::create_directories(usb / "1-1:1.0/ttyUSB0/tty/ttyUSB0");
        fs::create_directories(root_ / "devices/pnp0/tty/ttyS0");
        fs::create_directories(root_ / "class");
        fs::create_directories(root_ / "dev");
        std::ofstream(usb / "idVendor") << "0403\n";
        std::ofstream(usb / "idProduct") << "6001\n";
        std::ofstream(usb / "product") << "DMX USB PRO\n";
        fs::create_directory_symlink(usb / "1-1:1.0/ttyUSB0", usb / "1-1:1.0/ttyUSB0/tty/ttyUSB0/device");
        fs::create_directory_symlink(usb / "1-1:1.0/ttyUSB0/tty/ttyUSB0", root_ / "class/ttyUSB0");
        fs::create_directory_symlink(root_ / "devices/pnp0/tty/ttyS0", root_ / "class/ttyS0");

        device_ = ::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        ASSERT_GE(device_, 0);
        ASSERT_EQ(::grantpt(device_), 0);
        ASSERT_EQ(::unlockpt(device_), 0);
        fs::create_symlink(::ptsname(device_), root_ / "dev/ttyUSB0");
    }

    /// Removes the folders and the device.
    void TearDown() override {
        remove_device();
        fs::remove_all(root_);
    }

    /// Closes the device side, as if the user removes the USB cable.
    void remove_device() {
        if (device_ >= 0) {
            ::close(device_);
            device_ = -1;
        }
    }

    /// Reads a number of bytes on the device side.
    [[nodiscard]] std::vector<u8> device_read(usize size) const {
        std::vector<u8> out(size);
        usize done = 0;
        pollfd p{device_, POLLIN, 0};
        while (done < size && ::poll(&p, 1, 2000) > 0) {
            const auto n = ::read(device_, out.data() + done, size - done);
            if (n <= 0) {
                break;
            }
            done += static_cast<usize>(n);
        }
        out.resize(done);
        return out;
    }

    /// Makes the back end with the folders of the test.
    [[nodiscard]] std::unique_ptr<SerialBackend> backend() const {
        return detail::make_tty_backend(root_ / "class", root_ / "dev");
    }

    fs::path root_;
    int device_{-1};
};

/// The list has the USB port with the numbers and the name of its device, and not the fixed port.
TEST_F(TtySerialTest, Ports) {
    const auto ports = backend()->ports();
    ASSERT_TRUE(ports.ok());
    ASSERT_EQ(ports.value().size(), 1U);
    EXPECT_EQ(ports.value()[0], (SerialPortInfo{(root_ / "dev/ttyUSB0").string(), "DMX USB PRO", {0x0403, 0x6001}}));
    EXPECT_TRUE(detail::make_tty_backend(root_ / "nothing", root_ / "dev")->ports().value().empty());
}

/// All the byte values pass with no change, a second program gets no access, and a removed device gives an error.
TEST_F(TtySerialTest, ReadAndWrite) {
    const auto serial = backend();
    const std::string path = (root_ / "dev/ttyUSB0").string();
    auto opened = serial->open(path);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const auto connection = std::move(opened).value();
    if (::geteuid() != 0) {  // The administrator always gets access.
        EXPECT_EQ(serial->open(path).error().code, ErrorCode::conflict);
    }

    std::vector<u8> bytes(256);
    for (usize i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>(i);
    }
    ASSERT_TRUE(connection->write(bytes).ok());
    EXPECT_EQ(device_read(256), bytes);

    std::array<u8, 512> buffer{};
    EXPECT_EQ(connection->read(buffer, milliseconds(0)).value(), 0U);
    ASSERT_EQ(::write(device_, bytes.data(), bytes.size()), 256);
    usize got = 0;
    while (got < 256) {
        const auto n = connection->read(std::span(buffer).subspan(got), milliseconds(2000));
        ASSERT_TRUE(n.ok());
        ASSERT_GT(n.value(), 0U);
        got += n.value();
    }
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), buffer.begin()));

    remove_device();
    EXPECT_FALSE(connection->read(buffer, milliseconds(100)).ok());
    EXPECT_FALSE(connection->write(bytes).ok());
}

/// A file that is not there and a file that is not a serial port give errors.
TEST_F(TtySerialTest, OpenErrors) {
    EXPECT_EQ(backend()->open((root_ / "dev/ttyUSB7").string()).error().code, ErrorCode::not_found);
    std::ofstream(root_ / "dev/file") << "text";
    EXPECT_EQ(backend()->open((root_ / "dev/file").string()).error().code, ErrorCode::io);
}

/// The complete way: the output finds the interface on the pseudo-terminal and sends a frame to it.
TEST_F(TtySerialTest, LightOutputSends) {
    LightOutput output(make_usb_dmx_port({}, backend()));
    DmxFrame frame{};
    frame[9] = 123;
    output.set_frame(0, frame);
    output.start();
    EXPECT_EQ(device_read(7), (std::vector<u8>{0x7E, 3, 2, 0, 0, 0, 0xE7}));
    const std::vector<u8> answer{0x7E, 3, 5, 0, 44, 1, 9, 1, 40, 0xE7};
    ASSERT_EQ(::write(device_, answer.data(), answer.size()), static_cast<ssize_t>(answer.size()));
    const auto message = device_read(518);
    ASSERT_EQ(message.size(), 518U);
    EXPECT_EQ(message[1], 6);
    EXPECT_EQ(message[14], 123);
    EXPECT_EQ(message[517], 0xE7);
    output.stop();
}

}  // namespace
}  // namespace dc::control

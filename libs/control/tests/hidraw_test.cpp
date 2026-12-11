// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "platform/linux/hidraw.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

namespace {

using dc::control::HidDeviceInfo;

/// A temporary folder with a sysfs folder and a device folder.
class HidrawTest : public ::testing::Test {
protected:
    /// Makes the folders.
    void SetUp() override {
        root_ =
            std::filesystem::temp_directory_path() / ("dc_hidraw_" + std::to_string(::getpid()) + "_" +
                                                      ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_ / "dev");
    }

    /// Removes the folders.
    void TearDown() override { std::filesystem::remove_all(root_); }

    /// Makes the sysfs folder of a device with a uevent file and a report descriptor.
    void add_device(const std::string& file, const std::string& uevent, const std::vector<std::uint8_t>& descriptor) {
        const auto folder = root_ / "sys" / file / "device";
        std::filesystem::create_directories(folder);
        std::ofstream(folder / "uevent") << uevent;
        std::ofstream out(folder / "report_descriptor", std::ios::binary);
        out.write(reinterpret_cast<const char*>(descriptor.data()), static_cast<std::streamsize>(descriptor.size()));
    }

    std::filesystem::path root_;
};

/// A vendor descriptor with report IDs.
const std::vector<std::uint8_t> vendor_descriptor{0x06, 0x01, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x01, 0xC0};

/// The back end lists each hidraw folder with its name, IDs and usage, in number order.
TEST_F(HidrawTest, Devices) {
    add_device("hidraw10", "DRIVER=hid-generic\nHID_ID=0003:000017CC:00001710\nHID_NAME=Example DJ\n",
               vendor_descriptor);
    add_device("hidraw2", "HID_ID=0003:0000046D:0000C31C\nHID_NAME=Keyboard\n",
               {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0xC0});
    auto backend = dc::control::detail::make_hidraw_backend(root_ / "sys", root_ / "dev");
    auto devices = backend->devices();
    ASSERT_TRUE(devices.ok());
    const std::vector<HidDeviceInfo> expected = {
        {"hidraw:hidraw2", "Keyboard (046d:c31c)", 0x046D, 0xC31C, 1, 6},
        {"hidraw:hidraw10", "Example DJ (17cc:1710)", 0x17CC, 0x1710, 0xFF01, 1}};
    EXPECT_EQ(devices.value(), expected);
    auto none = dc::control::detail::make_hidraw_backend(root_ / "missing", root_ / "dev");
    EXPECT_TRUE(none->devices().value().empty());
    EXPECT_EQ(backend->open({"hidraw:../x", "x", 0, 0, 0, 0}, nullptr).error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(backend->open(expected[0], nullptr).error().code, dc::ErrorCode::not_found);
}

/// A report that the connection writes comes back to its receiver with the report ID taken off.
/// A FIFO stands in for the device file.
TEST_F(HidrawTest, ReadAndWrite) {
    add_device("hidraw0", "HID_ID=0003:000017CC:00001710\nHID_NAME=Example DJ\n", vendor_descriptor);
    const auto fifo = root_ / "dev" / "hidraw0";
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    auto backend = dc::control::detail::make_hidraw_backend(root_ / "sys", root_ / "dev");
    const auto devices = backend->devices().value();
    std::mutex mutex;
    std::condition_variable changed;
    std::uint8_t id = 0;
    std::vector<std::uint8_t> received;
    auto conn = backend->open(devices.at(0), [&](std::uint8_t report_id, std::span<const std::uint8_t> data) {
        std::lock_guard lock(mutex);
        id = report_id;
        received.assign(data.begin(), data.end());
        changed.notify_all();
    });
    ASSERT_TRUE(conn.ok()) << conn.error().message;
    const std::vector<std::uint8_t> data = {1, 2, 3, 4};
    ASSERT_TRUE(conn.value()->send(7, data).ok());
    {
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(5), [&] { return !received.empty(); });
    }
    EXPECT_EQ(id, 7);
    EXPECT_EQ(received, data);
    EXPECT_TRUE(conn.value()->alive());
    conn.value().reset();
}

}  // namespace

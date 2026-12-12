// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// USB HID devices: the HID controllers of the system, connections that read their input reports
/// and write their output reports, and the bit fields in a report.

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

/// One HID device (one top-level collection) of the system.
struct HidDeviceInfo {
    std::string id;     ///< The identifier of the device in its back end. It is stable while the device is connected.
    std::string name;   ///< The name for people and for presets: hid_device_name() of the product.
    u16 vendor_id{0};   ///< The USB vendor ID.
    u16 product_id{0};  ///< The USB product ID.
    u16 usage_page{0};  ///< The usage page of the top-level collection, for example 0xFF00 (vendor).
    u16 usage{0};       ///< The usage of the top-level collection.

    /// Compares two devices.
    friend bool operator==(const HidDeviceInfo&, const HidDeviceInfo&) = default;
};

/// One HID report: the report ID and the data after the ID. A device with no report IDs uses ID 0.
struct HidReport {
    u8 id{0};              ///< The report ID, or 0.
    std::vector<u8> data;  ///< The report data, without the report ID.

    /// Compares two reports.
    friend bool operator==(const HidReport&, const HidReport&) = default;
};

/// Receives the input reports of a device. The back end calls it on its own thread, once for each
/// report.
using HidReceiver = std::function<void(u8 report_id, std::span<const u8> data)>;

/// An open HID device. Destroy it to close the device. Destroying it waits until the receiver is
/// not running.
class HidConnection {
public:
    /// Closes the device.
    virtual ~HidConnection() = default;

    /// Writes an output report. Gives io when the device was removed.
    virtual Result<void> send(u8 report_id, std::span<const u8> data) = 0;

    /// Tells if the connection still works. It is false after the device was removed.
    [[nodiscard]] virtual bool alive() const noexcept = 0;
};

/// The HID devices of a system. The tests use a back end in memory.
class HidBackend {
public:
    /// Releases the back end. Close its connections first.
    virtual ~HidBackend() = default;

    /// Gives the devices that are connected now.
    [[nodiscard]] virtual Result<std::vector<HidDeviceInfo>> devices() = 0;

    /// Opens a device. The receiver gets its input reports until the connection is destroyed.
    [[nodiscard]] virtual Result<std::unique_ptr<HidConnection>> open(const HidDeviceInfo& device,
                                                                      HidReceiver receiver) = 0;
};

/// Gives the HID back end of the operating system: hidraw on Linux, IOKit on macOS and the HID API
/// of Windows. On other systems, devices() gives unsupported.
[[nodiscard]] std::unique_ptr<HidBackend> make_system_hid_backend();

/// Gives the name of a HID device: the product text, then the vendor and product IDs in lower-case
/// hexadecimal, for example "DJ Controller (17cc:1710)". A preset can match the name or the IDs.
[[nodiscard]] std::string hid_device_name(std::string_view product, u16 vendor_id, u16 product_id);

/// The facts of a HID report descriptor that core uses.
struct HidDescriptorInfo {
    bool report_ids{false};  ///< The device puts a report ID before each report.
    u16 usage_page{0};       ///< The usage page of the first top-level collection.
    u16 usage{0};            ///< The usage of the first top-level collection.
};

/// Reads the items of a HID report descriptor. It stops at the end of the data or at an item that
/// is cut off.
[[nodiscard]] HidDescriptorInfo parse_hid_descriptor(std::span<const u8> descriptor) noexcept;

/// Gives a bit field of report data, with the least significant bit first, as HID sends it. byte
/// and bit give the first bit; size is 1 to 32. Bits after the end of the data are 0.
[[nodiscard]] u32 hid_field(std::span<const u8> data, u16 byte, u8 bit, u8 size) noexcept;

/// Gives a field value as a signed number of size bits (two's complement).
[[nodiscard]] s32 hid_signed(u32 value, u8 size) noexcept;

/// Writes a bit field into report data. Bits after the end of the data are not written.
void set_hid_field(std::span<u8> data, u16 byte, u8 bit, u8 size, u32 value) noexcept;

}  // namespace dc::control

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// USB HID devices: the HID controllers of the system, connections that read their input reports
/// and write their output reports, and the bit fields in a report.

#include <deckcast/base/result.hpp>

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
    std::string id;    ///< The identifier of the device in its back end. It is stable while the device is connected.
    std::string name;  ///< The name for people and for presets: hid_device_name() of the product.
    std::uint16_t vendor_id{0};   ///< The USB vendor ID.
    std::uint16_t product_id{0};  ///< The USB product ID.
    std::uint16_t usage_page{0};  ///< The usage page of the top-level collection, for example 0xFF00 (vendor).
    std::uint16_t usage{0};       ///< The usage of the top-level collection.

    /// Compares two devices.
    friend bool operator==(const HidDeviceInfo&, const HidDeviceInfo&) = default;
};

/// One HID report: the report ID and the data after the ID. A device with no report IDs uses ID 0.
struct HidReport {
    std::uint8_t id{0};              ///< The report ID, or 0.
    std::vector<std::uint8_t> data;  ///< The report data, without the report ID.

    /// Compares two reports.
    friend bool operator==(const HidReport&, const HidReport&) = default;
};

/// Receives the input reports of a device. The back end calls it on its own thread, once for each
/// report.
using HidReceiver = std::function<void(std::uint8_t report_id, std::span<const std::uint8_t> data)>;

/// An open HID device. Destroy it to close the device. Destroying it waits until the receiver is
/// not running.
class HidConnection {
public:
    /// Closes the device.
    virtual ~HidConnection() = default;

    /// Writes an output report. Gives io when the device was removed.
    virtual Result<void> send(std::uint8_t report_id, std::span<const std::uint8_t> data) = 0;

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
[[nodiscard]] std::string hid_device_name(std::string_view product, std::uint16_t vendor_id, std::uint16_t product_id);

/// The facts of a HID report descriptor that core uses.
struct HidDescriptorInfo {
    bool report_ids{false};       ///< The device puts a report ID before each report.
    std::uint16_t usage_page{0};  ///< The usage page of the first top-level collection.
    std::uint16_t usage{0};       ///< The usage of the first top-level collection.
};

/// Reads the items of a HID report descriptor. It stops at the end of the data or at an item that
/// is cut off.
[[nodiscard]] HidDescriptorInfo parse_hid_descriptor(std::span<const std::uint8_t> descriptor) noexcept;

/// Gives a bit field of report data, with the least significant bit first, as HID sends it. byte
/// and bit give the first bit; size is 1 to 32. Bits after the end of the data are 0.
[[nodiscard]] std::uint32_t hid_field(std::span<const std::uint8_t> data, std::uint16_t byte, std::uint8_t bit,
                                      std::uint8_t size) noexcept;

/// Gives a field value as a signed number of size bits (two's complement).
[[nodiscard]] std::int32_t hid_signed(std::uint32_t value, std::uint8_t size) noexcept;

/// Writes a bit field into report data. Bits after the end of the data are not written.
void set_hid_field(std::span<std::uint8_t> data, std::uint16_t byte, std::uint8_t bit, std::uint8_t size,
                   std::uint32_t value) noexcept;

}  // namespace dc::control

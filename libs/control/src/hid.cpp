// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/hid.hpp>

#include <array>

namespace dc::control {

/// Gives the product text with the vendor and product IDs.
std::string hid_device_name(std::string_view product, std::uint16_t vendor_id, std::uint16_t product_id) {
    constexpr std::string_view digits = "0123456789abcdef";
    /// Gives four lower-case hexadecimal digits.
    const auto hex4 = [&](std::uint16_t v) {
        std::string out(4, '0');
        for (int i = 3; i >= 0; --i) {
            out[static_cast<std::size_t>(i)] = digits[v & 0xFU];
            v = static_cast<std::uint16_t>(v >> 4U);
        }
        return out;
    };
    std::string name(product);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\0')) {
        name.pop_back();
    }
    if (name.empty()) {
        name = "HID device";
    }
    return name + " (" + hex4(vendor_id) + ":" + hex4(product_id) + ")";
}

/// Reads the short items of a report descriptor: Usage Page, Usage, Report ID and Collection.
HidDescriptorInfo parse_hid_descriptor(std::span<const std::uint8_t> descriptor) noexcept {
    HidDescriptorInfo info;
    std::uint16_t page = 0;
    std::uint16_t usage = 0;
    bool have_usage = false;
    bool have_top = false;
    std::size_t i = 0;
    while (i < descriptor.size()) {
        const std::uint8_t prefix = descriptor[i];
        if (prefix == 0xFE) {  // A long item: size, tag, then the data.
            if (i + 1 >= descriptor.size()) {
                break;
            }
            i += 3U + descriptor[i + 1];
            continue;
        }
        constexpr std::array<std::size_t, 4> sizes{0, 1, 2, 4};
        const std::size_t size = sizes[prefix & 0x03U];
        if (i + 1 + size > descriptor.size()) {
            break;
        }
        std::uint32_t value = 0;
        for (std::size_t k = 0; k < size; ++k) {
            value |= static_cast<std::uint32_t>(descriptor[i + 1 + k]) << (8U * k);
        }
        switch (prefix & 0xFCU) {
            case 0x04:  // Usage Page (global).
                page = static_cast<std::uint16_t>(value);
                break;
            case 0x08:  // Usage (local). A 4-byte usage has the page in its high half.
                if (!have_usage) {
                    usage = static_cast<std::uint16_t>(value);
                    if (size == 4) {
                        page = static_cast<std::uint16_t>(value >> 16U);
                    }
                    have_usage = true;
                }
                break;
            case 0x84:  // Report ID (global).
                info.report_ids = true;
                break;
            case 0xA0:  // Collection (main).
                if (!have_top) {
                    info.usage_page = page;
                    info.usage = usage;
                    have_top = true;
                }
                have_usage = false;
                break;
            case 0x80:  // Input (main).
            case 0x90:  // Output (main).
            case 0xB0:  // Feature (main).
            case 0xC0:  // End Collection (main).
                have_usage = false;
                break;
            default: break;
        }
        i += 1 + size;
    }
    return info;
}

/// Gives a bit field, least significant bit first.
std::uint32_t hid_field(std::span<const std::uint8_t> data, std::uint16_t byte, std::uint8_t bit,
                        std::uint8_t size) noexcept {
    std::uint32_t value = 0;
    const std::size_t first = static_cast<std::size_t>(byte) * 8U + bit;
    for (std::size_t k = 0; k < size && k < 32; ++k) {
        const std::size_t at = first + k;
        const std::size_t index = at / 8U;
        if (index >= data.size()) {
            break;
        }
        if (((static_cast<unsigned>(data[index]) >> (at % 8U)) & 1U) != 0) {
            value |= 1U << k;
        }
    }
    return value;
}

/// Gives a field value as a signed number of size bits.
std::int32_t hid_signed(std::uint32_t value, std::uint8_t size) noexcept {
    if (size == 0 || size >= 32) {
        return static_cast<std::int32_t>(value);
    }
    const std::uint32_t sign = 1U << (size - 1U);
    const std::uint32_t mask = (1U << size) - 1U;
    value &= mask;
    return (value & sign) != 0 ? static_cast<std::int32_t>(value) - static_cast<std::int32_t>(mask) - 1
                               : static_cast<std::int32_t>(value);
}

/// Writes a bit field, least significant bit first.
void set_hid_field(std::span<std::uint8_t> data, std::uint16_t byte, std::uint8_t bit, std::uint8_t size,
                   std::uint32_t value) noexcept {
    const std::size_t first = static_cast<std::size_t>(byte) * 8U + bit;
    for (std::size_t k = 0; k < size && k < 32; ++k) {
        const std::size_t at = first + k;
        const std::size_t index = at / 8U;
        if (index >= data.size()) {
            break;
        }
        const auto mask = static_cast<std::uint8_t>(1U << (at % 8U));
        if (((value >> k) & 1U) != 0) {
            data[index] = static_cast<std::uint8_t>(data[index] | mask);
        } else {
            data[index] = static_cast<std::uint8_t>(data[index] & ~mask);
        }
    }
}

}  // namespace dc::control

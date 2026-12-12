// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/hid.hpp>

#include <deckcast/base/types.hpp>

#include <array>

namespace dc::control {

/// Gives the product text with the vendor and product IDs.
std::string hid_device_name(std::string_view product, u16 vendor_id, u16 product_id) {
    constexpr std::string_view digits = "0123456789abcdef";
    /// Gives four lower-case hexadecimal digits.
    const auto hex4 = [&](u16 v) {
        std::string out(4, '0');
        for (int i = 3; i >= 0; --i) {
            out[static_cast<usize>(i)] = digits[v & 0xFU];
            v = static_cast<u16>(v >> 4U);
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
HidDescriptorInfo parse_hid_descriptor(std::span<const u8> descriptor) noexcept {
    HidDescriptorInfo info;
    u16 page = 0;
    u16 usage = 0;
    bool have_usage = false;
    bool have_top = false;
    usize i = 0;
    while (i < descriptor.size()) {
        const u8 prefix = descriptor[i];
        if (prefix == 0xFE) {  // A long item: size, tag, then the data.
            if (i + 1 >= descriptor.size()) {
                break;
            }
            i += 3U + descriptor[i + 1];
            continue;
        }
        constexpr std::array<usize, 4> sizes{0, 1, 2, 4};
        const usize size = sizes[prefix & 0x03U];
        if (i + 1 + size > descriptor.size()) {
            break;
        }
        u32 value = 0;
        for (usize k = 0; k < size; ++k) {
            value |= static_cast<u32>(descriptor[i + 1 + k]) << (8U * k);
        }
        switch (prefix & 0xFCU) {
            case 0x04:  // Usage Page (global).
                page = static_cast<u16>(value);
                break;
            case 0x08:  // Usage (local). A 4-byte usage has the page in its high half.
                if (!have_usage) {
                    usage = static_cast<u16>(value);
                    if (size == 4) {
                        page = static_cast<u16>(value >> 16U);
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
u32 hid_field(std::span<const u8> data, u16 byte, u8 bit, u8 size) noexcept {
    u32 value = 0;
    const usize first = static_cast<usize>(byte) * 8U + bit;
    for (usize k = 0; k < size && k < 32; ++k) {
        const usize at = first + k;
        const usize index = at / 8U;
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
s32 hid_signed(u32 value, u8 size) noexcept {
    if (size == 0 || size >= 32) {
        return static_cast<s32>(value);
    }
    const u32 sign = 1U << (size - 1U);
    const u32 mask = (1U << size) - 1U;
    value &= mask;
    return (value & sign) != 0 ? static_cast<s32>(value) - static_cast<s32>(mask) - 1 : static_cast<s32>(value);
}

/// Writes a bit field, least significant bit first.
void set_hid_field(std::span<u8> data, u16 byte, u8 bit, u8 size, u32 value) noexcept {
    const usize first = static_cast<usize>(byte) * 8U + bit;
    for (usize k = 0; k < size && k < 32; ++k) {
        const usize at = first + k;
        const usize index = at / 8U;
        if (index >= data.size()) {
            break;
        }
        const auto mask = static_cast<u8>(1U << (at % 8U));
        if (((value >> k) & 1U) != 0) {
            data[index] = static_cast<u8>(data[index] | mask);
        } else {
            data[index] = static_cast<u8>(data[index] & ~mask);
        }
    }
}

}  // namespace dc::control

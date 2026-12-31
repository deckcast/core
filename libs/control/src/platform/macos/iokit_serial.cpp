// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The serial ports of macOS: IOKit finds them, and the POSIX functions open them.

#include <deckcast/control/serial.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>

#include <vector>

#include "platform/posix/posix_serial.hpp"

namespace dc::control {

namespace {

/// Finds a property of a service or of the devices above it. The caller releases the value. Gives null when no device
/// has the property.
CFTypeRef find_property(io_object_t service, CFStringRef key) {
    return IORegistryEntrySearchCFProperty(service, kIOServicePlane, key, kCFAllocatorDefault,
                                           kIORegistryIterateRecursively | kIORegistryIterateParents);
}

/// Gives a number property, or 0.
u16 number_property(io_object_t service, CFStringRef key) {
    s32 out = 0;
    if (const CFTypeRef value = find_property(service, key); value != nullptr) {
        if (CFGetTypeID(value) == CFNumberGetTypeID()) {
            CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt32Type, &out);
        }
        CFRelease(value);
    }
    return static_cast<u16>(out);
}

/// Gives a text property as UTF-8 text, or empty text.
std::string text_property(io_object_t service, CFStringRef key) {
    std::string out;
    if (const CFTypeRef value = find_property(service, key); value != nullptr) {
        if (CFGetTypeID(value) == CFStringGetTypeID()) {
            const auto text = static_cast<CFStringRef>(value);
            const CFIndex size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
            std::vector<char> buffer(static_cast<usize>(size), '\0');
            if (CFStringGetCString(text, buffer.data(), size, kCFStringEncodingUTF8)) {
                out = buffer.data();
            }
        }
        CFRelease(value);
    }
    return out;
}

/// The serial ports of IOKit.
class MacSerialBackend final : public SerialBackend {
public:
    /// Gives the callout file of each port. This file does not wait for a modem when it opens.
    Result<std::vector<SerialPortInfo>> ports() override {
        io_iterator_t services = 0;
        // The function releases the dictionary. Port 0 is the default port of IOKit.
        if (IOServiceGetMatchingServices(0, IOServiceMatching(kIOSerialBSDServiceValue), &services) != KERN_SUCCESS) {
            return Error{ErrorCode::io, "Cannot list the serial ports."};
        }
        std::vector<SerialPortInfo> out;
        for (io_object_t service = IOIteratorNext(services); service != 0; service = IOIteratorNext(services)) {
            const std::string path = text_property(service, CFSTR(kIOCalloutDeviceKey));
            const std::string product = text_property(service, CFSTR("USB Product Name"));
            if (!path.empty()) {
                out.push_back(
                    {path,
                     product.empty() ? path : product,
                     {number_property(service, CFSTR("idVendor")), number_property(service, CFSTR("idProduct"))}});
            }
            IOObjectRelease(service);
        }
        IOObjectRelease(services);
        return out;
    }

    /// Opens the callout file.
    Result<std::unique_ptr<SerialConnection>> open(const std::string& path) override {
        return detail::open_posix_serial(path);
    }
};

}  // namespace

/// Gives the serial ports of macOS.
std::unique_ptr<SerialBackend> make_system_serial_backend() {
    return std::make_unique<MacSerialBackend>();
}

}  // namespace dc::control

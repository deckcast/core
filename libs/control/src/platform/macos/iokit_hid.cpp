// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The HID back end of macOS: an IOHIDManager finds the HID devices, and an IOHIDDevice reads and
// writes the reports of one device. Each connection has a thread with a run loop for the callbacks.

#include <deckcast/control/hid.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace dc::control {

namespace {

/// The prefix of the identifiers of this back end.
constexpr std::string_view id_prefix = "iokit:";

/// Gives a number property of a device, or 0.
std::int64_t number_property(IOHIDDeviceRef device, const char* key) {
    CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    if (name == nullptr) {
        return 0;
    }
    CFTypeRef value = IOHIDDeviceGetProperty(device, name);
    CFRelease(name);
    std::int64_t out = 0;
    if (value != nullptr && CFGetTypeID(value) == CFNumberGetTypeID()) {
        CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &out);
    }
    return out;
}

/// Gives a text property of a device as UTF-8 text, or empty text.
std::string string_property(IOHIDDeviceRef device, const char* key) {
    CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    if (name == nullptr) {
        return {};
    }
    CFTypeRef value = IOHIDDeviceGetProperty(device, name);
    CFRelease(name);
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
        return {};
    }
    const auto text = static_cast<CFStringRef>(value);
    const CFIndex size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
    std::vector<char> buffer(static_cast<std::size_t>(size), '\0');
    if (!CFStringGetCString(text, buffer.data(), size, kCFStringEncodingUTF8)) {
        return {};
    }
    return buffer.data();
}

/// Gives the registry entry ID of the service of a device, or 0.
std::uint64_t entry_id(IOHIDDeviceRef device) {
    std::uint64_t id = 0;
    const io_service_t service = IOHIDDeviceGetService(device);
    if (service == MACH_PORT_NULL || IORegistryEntryGetRegistryEntryID(service, &id) != KERN_SUCCESS) {
        return 0;
    }
    return id;
}

/// Gives the registry entry ID in an identifier "iokit:<id>", or 0.
std::uint64_t parse_id(const std::string& id) {
    if (id.rfind(id_prefix, 0) != 0) {
        return 0;
    }
    try {
        return static_cast<std::uint64_t>(std::stoull(id.substr(id_prefix.size())));
    } catch (...) {
        return 0;
    }
}

/// Gives the facts of a device for the list of devices.
HidDeviceInfo describe(IOHIDDeviceRef device) {
    const auto vendor = static_cast<std::uint16_t>(number_property(device, kIOHIDVendorIDKey));
    const auto product = static_cast<std::uint16_t>(number_property(device, kIOHIDProductIDKey));
    return {std::string(id_prefix) + std::to_string(entry_id(device)),
            hid_device_name(string_property(device, kIOHIDProductKey), vendor, product),
            vendor,
            product,
            static_cast<std::uint16_t>(number_property(device, kIOHIDPrimaryUsagePageKey)),
            static_cast<std::uint16_t>(number_property(device, kIOHIDPrimaryUsageKey))};
}

/// An open HID device. A thread runs a run loop that calls the input report callback.
class MacHidConnection final : public HidConnection {
public:
    /// Uses an open device with its report sizes, and starts the run loop thread.
    MacHidConnection(IOHIDDeviceRef device, std::size_t input_size, std::size_t output_size, HidReceiver receiver)
        : device_(device), output_size_(output_size), receiver_(std::move(receiver)), buffer_(input_size, 0) {
        IOHIDDeviceRegisterInputReportCallback(device_, buffer_.data(), static_cast<CFIndex>(buffer_.size()),
                                               &MacHidConnection::on_report, this);
        IOHIDDeviceRegisterRemovalCallback(device_, &MacHidConnection::on_removal, this);
        thread_ = std::thread([this] { run(); });
    }

    /// Stops the thread, then closes and releases the device.
    ~MacHidConnection() override {
        stop_ = true;
        thread_.join();
        IOHIDDeviceClose(device_, kIOHIDOptionsTypeNone);
        CFRelease(device_);
    }

    MacHidConnection(const MacHidConnection&) = delete;
    MacHidConnection& operator=(const MacHidConnection&) = delete;

    /// Writes one output report. The data starts with the report ID when the ID is not 0.
    Result<void> send(std::uint8_t report_id, std::span<const std::uint8_t> data) override {
        if (output_size_ == 0) {
            return fail(ErrorCode::unsupported, "The HID device has no output reports.");
        }
        if (!alive_) {
            return fail(ErrorCode::io, "The HID device was removed.");
        }
        std::vector<std::uint8_t> bytes;
        bytes.reserve(data.size() + 1);
        if (report_id != 0) {
            bytes.push_back(report_id);
        }
        bytes.insert(bytes.end(), data.begin(), data.end());
        std::lock_guard lock(write_mutex_);
        const IOReturn result = IOHIDDeviceSetReport(device_, kIOHIDReportTypeOutput, report_id, bytes.data(),
                                                     static_cast<CFIndex>(bytes.size()));
        if (result != kIOReturnSuccess) {
            return fail(ErrorCode::io, "A HID write failed (IOReturn " + std::to_string(result) + ").");
        }
        return {};
    }

    /// Tells if the device is still connected.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    /// Schedules the device on the run loop of the thread and runs the loop until stop_ is set.
    void run() {
        CFRunLoopRef loop = CFRunLoopGetCurrent();
        IOHIDDeviceScheduleWithRunLoop(device_, loop, kCFRunLoopDefaultMode);
        while (!stop_) {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
        }
        IOHIDDeviceUnscheduleFromRunLoop(device_, loop, kCFRunLoopDefaultMode);
    }

    /// Receives one input report. The data starts with the report ID when the ID is not 0.
    static void on_report(void* context, IOReturn result, void* /*sender*/, IOHIDReportType /*type*/,
                          uint32_t report_id, uint8_t* report, CFIndex length) {
        auto* self = static_cast<MacHidConnection*>(context);
        if (result != kIOReturnSuccess || report == nullptr || length < 0) {
            return;
        }
        std::span<const std::uint8_t> data(report, static_cast<std::size_t>(length));
        if (report_id != 0 && !data.empty() && data.front() == report_id) {
            data = data.subspan(1);
        }
        self->receiver_(static_cast<std::uint8_t>(report_id), data);
    }

    /// Records that the device was removed.
    static void on_removal(void* context, IOReturn /*result*/, void* /*sender*/) {
        static_cast<MacHidConnection*>(context)->alive_ = false;
    }

    IOHIDDeviceRef device_;
    std::size_t output_size_;
    HidReceiver receiver_;
    std::vector<std::uint8_t> buffer_;
    std::mutex write_mutex_;
    std::atomic<bool> alive_{true};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

/// The HID devices of macOS.
class MacHidBackend final : public HidBackend {
public:
    /// Gives each HID device that IOKit knows. Listing does not open the devices.
    Result<std::vector<HidDeviceInfo>> devices() override {
        IOHIDManagerRef manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        if (manager == nullptr) {
            return fail(ErrorCode::io, "Cannot make an IOHIDManager.");
        }
        IOHIDManagerSetDeviceMatching(manager, nullptr);
        std::vector<HidDeviceInfo> out;
        CFSetRef set = IOHIDManagerCopyDevices(manager);
        if (set != nullptr) {
            std::vector<const void*> items(static_cast<std::size_t>(CFSetGetCount(set)), nullptr);
            CFSetGetValues(set, items.data());
            for (const void* item : items) {
                auto* device = static_cast<IOHIDDeviceRef>(const_cast<void*>(item));
                if (device != nullptr && entry_id(device) != 0) {
                    out.push_back(describe(device));
                }
            }
            CFRelease(set);
        }
        CFRelease(manager);
        std::sort(out.begin(), out.end(), [](const HidDeviceInfo& a, const HidDeviceInfo& b) { return a.id < b.id; });
        return out;
    }

    /// Finds the service with the registry entry ID and opens its device.
    Result<std::unique_ptr<HidConnection>> open(const HidDeviceInfo& device, HidReceiver receiver) override {
        const std::uint64_t id = parse_id(device.id);
        if (id == 0) {
            return fail(ErrorCode::invalid_argument, "The device " + device.id + " is not a macOS HID device.");
        }
        // The matching dictionary is consumed by IOServiceGetMatchingService.
        const io_service_t service = IOServiceGetMatchingService(MACH_PORT_NULL, IORegistryEntryIDMatching(id));
        if (service == MACH_PORT_NULL) {
            return fail(ErrorCode::not_found, "The HID device " + device.name + " is not connected.");
        }
        IOHIDDeviceRef handle = IOHIDDeviceCreate(kCFAllocatorDefault, service);
        IOObjectRelease(service);
        if (handle == nullptr) {
            return fail(ErrorCode::io, "Cannot use the HID device " + device.name + ".");
        }
        const IOReturn result = IOHIDDeviceOpen(handle, kIOHIDOptionsTypeNone);
        if (result != kIOReturnSuccess) {
            CFRelease(handle);
            const auto code = result == kIOReturnNotPermitted || result == kIOReturnExclusiveAccess ||
                                      result == kIOReturnNotPrivileged
                                  ? ErrorCode::conflict
                                  : ErrorCode::io;
            const std::string hint = result == kIOReturnNotPermitted
                                         ? " Give the application Input Monitoring access in the system settings."
                                         : "";
            return fail(code, "Cannot open the HID device " + device.name + " (IOReturn " + std::to_string(result) +
                                  ")." + hint);
        }
        const auto input_size = static_cast<std::size_t>(number_property(handle, kIOHIDMaxInputReportSizeKey));
        const auto output_size = static_cast<std::size_t>(number_property(handle, kIOHIDMaxOutputReportSizeKey));
        if (input_size == 0) {
            IOHIDDeviceClose(handle, kIOHIDOptionsTypeNone);
            CFRelease(handle);
            return fail(ErrorCode::unsupported, "The HID device " + device.name + " has no input reports.");
        }
        return std::unique_ptr<HidConnection>(
            new MacHidConnection(handle, input_size, output_size, std::move(receiver)));
    }
};

}  // namespace

/// Gives the HID back end of macOS.
std::unique_ptr<HidBackend> make_system_hid_backend() {
    return std::make_unique<MacHidBackend>();
}

}  // namespace dc::control

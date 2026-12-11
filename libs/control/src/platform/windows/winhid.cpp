// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The HID back end of Windows: SetupAPI finds the HID device interfaces, and the HID API of the
// Windows SDK (hid.dll) gives their names and report sizes. Reads and writes use overlapped I/O.

#include <deckcast/control/hid.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// setupapi.h and the HID headers need the types of windows.h.
#include <hidsdi.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace dc::control {

namespace {

/// Gives a UTF-8 string from a UTF-16 string of the API.
std::string utf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

/// Gives a UTF-16 string for the API from a UTF-8 string.
std::wstring wide(const std::string& text) {
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 1) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), size);
    return out;
}

/// The prefix of the identifiers of this back end.
constexpr std::string_view id_prefix = "winhid:";

/// Closes a handle when it goes out of scope.
class Handle {
public:
    /// Takes a handle. INVALID_HANDLE_VALUE and null are empty.
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) noexcept : h_(h) {}

    /// Closes the handle.
    ~Handle() { reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    /// Closes the handle and takes another.
    void reset(HANDLE h = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) {
            ::CloseHandle(h_);
        }
        h_ = h;
    }

    /// Tells if the handle is open.
    [[nodiscard]] bool valid() const noexcept { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }

    /// Gives the handle.
    [[nodiscard]] HANDLE get() const noexcept { return h_; }

private:
    HANDLE h_;
};

/// The facts of an open HID handle.
struct Caps {
    std::uint16_t vendor{0};
    std::uint16_t product{0};
    std::string name;
    std::uint16_t usage_page{0};
    std::uint16_t usage{0};
    std::size_t input_length{0};
    std::size_t output_length{0};
};

/// Reads the attributes, the product text and the capabilities of a handle.
bool read_caps(HANDLE h, Caps& caps) {
    HIDD_ATTRIBUTES attributes{};
    attributes.Size = sizeof(attributes);
    if (!::HidD_GetAttributes(h, &attributes)) {
        return false;
    }
    caps.vendor = attributes.VendorID;
    caps.product = attributes.ProductID;
    std::array<wchar_t, 256> product{};
    if (::HidD_GetProductString(h, product.data(), static_cast<ULONG>(product.size() * sizeof(wchar_t)))) {
        product.back() = L'\0';
        caps.name = utf8(product.data());
    }
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (::HidD_GetPreparsedData(h, &preparsed)) {
        HIDP_CAPS c{};
        if (::HidP_GetCaps(preparsed, &c) == HIDP_STATUS_SUCCESS) {
            caps.usage_page = c.UsagePage;
            caps.usage = c.Usage;
            caps.input_length = c.InputReportByteLength;
            caps.output_length = c.OutputReportByteLength;
        }
        ::HidD_FreePreparsedData(preparsed);
    }
    return true;
}

/// An open HID device. A thread reads its input reports with overlapped I/O.
class WinHidConnection final : public HidConnection {
public:
    /// Uses an open handle with its report lengths, and starts the reader thread.
    WinHidConnection(HANDLE device, std::size_t input_length, std::size_t output_length, HidReceiver receiver)
        : device_(device),
          input_length_(input_length),
          output_length_(output_length),
          receiver_(std::move(receiver)),
          stop_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          read_event_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          write_event_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        thread_ = std::thread([this] { run(); });
    }

    /// Stops the thread and closes the device.
    ~WinHidConnection() override {
        ::SetEvent(stop_.get());
        thread_.join();
    }

    WinHidConnection(const WinHidConnection&) = delete;
    WinHidConnection& operator=(const WinHidConnection&) = delete;

    /// Writes one output report: the report ID, the data, and zeros to the output report length.
    Result<void> send(std::uint8_t report_id, std::span<const std::uint8_t> data) override {
        if (output_length_ == 0) {
            return fail(ErrorCode::unsupported, "The HID device has no output reports.");
        }
        std::vector<std::uint8_t> bytes(std::max(output_length_, data.size() + 1), 0);
        bytes[0] = report_id;
        std::copy(data.begin(), data.end(), bytes.begin() + 1);
        std::lock_guard lock(write_mutex_);
        OVERLAPPED ov{};
        ov.hEvent = write_event_.get();
        ::ResetEvent(ov.hEvent);
        DWORD written = 0;
        if (!::WriteFile(device_.get(), bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &ov) &&
            ::GetLastError() != ERROR_IO_PENDING) {
            alive_ = false;
            return fail(ErrorCode::io, "A HID write failed.");
        }
        if (::WaitForSingleObject(ov.hEvent, 1000) != WAIT_OBJECT_0) {
            ::CancelIoEx(device_.get(), &ov);
            ::GetOverlappedResult(device_.get(), &ov, &written, TRUE);
            return fail(ErrorCode::io, "A HID write timed out.");
        }
        if (!::GetOverlappedResult(device_.get(), &ov, &written, FALSE)) {
            alive_ = false;
            return fail(ErrorCode::io, "A HID write failed.");
        }
        return {};
    }

    /// Tells if the device still gives data.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    /// Reads reports until the stop event is set or a read fails. Windows puts the report ID, or
    /// 0, before each report.
    void run() {
        std::vector<std::uint8_t> buffer(std::max<std::size_t>(input_length_, 2), 0);
        while (true) {
            OVERLAPPED ov{};
            ov.hEvent = read_event_.get();
            ::ResetEvent(ov.hEvent);
            DWORD got = 0;
            if (!::ReadFile(device_.get(), buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, &ov) &&
                ::GetLastError() != ERROR_IO_PENDING) {
                alive_ = false;
                return;
            }
            const std::array<HANDLE, 2> events{ov.hEvent, stop_.get()};
            const DWORD which = ::WaitForMultipleObjects(2, events.data(), FALSE, INFINITE);
            if (which != WAIT_OBJECT_0) {
                ::CancelIoEx(device_.get(), &ov);
                ::GetOverlappedResult(device_.get(), &ov, &got, TRUE);
                return;
            }
            if (!::GetOverlappedResult(device_.get(), &ov, &got, FALSE)) {
                alive_ = false;
                return;
            }
            if (got >= 1) {
                receiver_(buffer[0],
                          std::span<const std::uint8_t>(buffer.data() + 1, static_cast<std::size_t>(got) - 1));
            }
        }
    }

    Handle device_;
    std::size_t input_length_;
    std::size_t output_length_;
    HidReceiver receiver_;
    Handle stop_;
    Handle read_event_;
    Handle write_event_;
    std::mutex write_mutex_;
    std::atomic<bool> alive_{true};
    std::thread thread_;
};

/// The HID devices of Windows.
class WinHidBackend final : public HidBackend {
public:
    /// Gives each present HID device interface that tells its attributes.
    Result<std::vector<HidDeviceInfo>> devices() override {
        GUID guid{};
        ::HidD_GetHidGuid(&guid);
        HDEVINFO set = ::SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE) {
            return fail(ErrorCode::io, "Cannot list the HID devices.");
        }
        std::vector<HidDeviceInfo> out;
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        for (DWORD i = 0; ::SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &iface); ++i) {
            DWORD needed = 0;
            ::SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &needed, nullptr);
            if (needed < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) {
                continue;
            }
            std::vector<std::uint8_t> storage(needed, 0);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if (!::SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, needed, nullptr, nullptr)) {
                continue;
            }
            // Access 0 reads the attributes, also of keyboards and mice that the system holds.
            Handle h(::CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                   nullptr));
            Caps caps;
            if (!h.valid() || !read_caps(h.get(), caps)) {
                continue;
            }
            out.push_back({std::string(id_prefix) + utf8(detail->DevicePath),
                           hid_device_name(caps.name, caps.vendor, caps.product), caps.vendor, caps.product,
                           caps.usage_page, caps.usage});
        }
        ::SetupDiDestroyDeviceInfoList(set);
        return out;
    }

    /// Opens the device for overlapped reads and writes.
    Result<std::unique_ptr<HidConnection>> open(const HidDeviceInfo& device, HidReceiver receiver) override {
        if (device.id.rfind(id_prefix, 0) != 0) {
            return fail(ErrorCode::invalid_argument, "The device " + device.id + " is not a Windows HID device.");
        }
        const auto path = wide(device.id.substr(id_prefix.size()));
        HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD error = ::GetLastError();
            const auto code = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND     ? ErrorCode::not_found
                              : error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION ? ErrorCode::conflict
                                                                                                 : ErrorCode::io;
            return fail(code, "Cannot open the HID device " + device.name + " (error " + std::to_string(error) + ").");
        }
        Caps caps;
        if (!read_caps(h, caps) || caps.input_length == 0) {
            ::CloseHandle(h);
            return fail(ErrorCode::unsupported, "The HID device " + device.name + " has no input reports.");
        }
        return std::unique_ptr<HidConnection>(
            new WinHidConnection(h, caps.input_length, caps.output_length, std::move(receiver)));
    }
};

}  // namespace

/// Gives the HID back end of Windows.
std::unique_ptr<HidBackend> make_system_hid_backend() {
    return std::make_unique<WinHidBackend>();
}

}  // namespace dc::control

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The serial ports of Windows: COM ports through the Win32 communications functions, and the list of ports through
// SetupAPI.

#include <deckcast/fs/serial_port.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// clang-format off
#include <initguid.h>
#include <devguid.h>
#include <setupapi.h>
// clang-format on

#include <algorithm>
#include <cwctype>
#include <string>

namespace dc::fs {
namespace {

/// Gives the text of GetLastError().
std::string os_error() {
    return "Windows error " + std::to_string(::GetLastError());
}

/// Converts UTF-16 to UTF-8.
std::string narrow(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int n =
        ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<usize>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

/// Converts UTF-8 to UTF-16.
std::wstring widen(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<usize>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

/// A COM port.
class WindowsSerialPort final : public SerialPort {
public:
    /// Keeps the name to open the port again.
    explicit WindowsSerialPort(std::string name) : name_(std::move(name)) {}
    /// Closes the port.
    ~WindowsSerialPort() override { close_port(); }
    WindowsSerialPort(const WindowsSerialPort&) = delete;
    WindowsSerialPort& operator=(const WindowsSerialPort&) = delete;

    /// Opens the port as \\.\COMn and sets 8N1 without flow control.
    Result<void> open_port() {
        std::string path = name_;
        if (path.rfind("\\\\.\\", 0) != 0) {
            path = "\\\\.\\" + path;
        }
        handle_ =
            ::CreateFileW(widen(path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            const DWORD e = ::GetLastError();
            return fail(e == ERROR_FILE_NOT_FOUND ? ErrorCode::not_found : ErrorCode::io, name_ + ": " + os_error());
        }
        return set_baud(baud_);
    }

    /// Writes until all bytes are sent.
    Result<void> write(std::span<const u8> bytes) override {
        usize done = 0;
        while (done < bytes.size()) {
            DWORD n = 0;
            const auto part = static_cast<DWORD>(std::min<usize>(bytes.size() - done, 1U << 20));
            if (!::WriteFile(handle_, bytes.data() + done, part, &n, nullptr)) {
                return fail(ErrorCode::io, name_ + ": " + os_error());
            }
            done += n;
        }
        return {};
    }

    /// Sets the time-outs so that the read waits for the first byte and then gives what is there.
    Result<usize> read(std::span<u8> out, u32 timeout_ms) override {
        if (out.empty()) {
            return usize{0};
        }
        COMMTIMEOUTS t{};
        t.ReadIntervalTimeout = MAXDWORD;
        t.ReadTotalTimeoutMultiplier = MAXDWORD;
        t.ReadTotalTimeoutConstant = std::max<DWORD>(timeout_ms, 1);
        t.WriteTotalTimeoutConstant = 0;
        ::SetCommTimeouts(handle_, &t);
        DWORD n = 0;
        const auto part = static_cast<DWORD>(std::min<usize>(out.size(), 1U << 20));
        if (!::ReadFile(handle_, out.data(), part, &n, nullptr)) {
            return fail(ErrorCode::io, name_ + ": " + os_error());
        }
        return static_cast<usize>(n);
    }

    /// Sets the baud rate and 8N1 with SetCommState, which takes any rate.
    Result<void> set_baud(u32 baud) override {
        DCB dcb{};
        dcb.DCBlength = sizeof dcb;
        if (!::GetCommState(handle_, &dcb)) {
            return fail(ErrorCode::io, name_ + ": " + os_error());
        }
        dcb.BaudRate = baud;
        dcb.ByteSize = 8;
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_ENABLE;
        dcb.fOutX = FALSE;
        dcb.fInX = FALSE;
        if (!::SetCommState(handle_, &dcb)) {
            return fail(ErrorCode::io, name_ + ": " + os_error());
        }
        baud_ = baud;
        return {};
    }

    /// Drops the received bytes.
    Result<void> flush_input() override { return purge(PURGE_RXCLEAR | PURGE_RXABORT); }

    /// Drops the bytes that are not sent.
    Result<void> flush_output() override { return purge(PURGE_TXCLEAR | PURGE_TXABORT); }

    /// Closes and opens the port.
    Result<void> reopen() override {
        close_port();
        return open_port();
    }

private:
    /// Runs PurgeComm.
    Result<void> purge(DWORD flags) {
        if (!::PurgeComm(handle_, flags)) {
            return fail(ErrorCode::io, name_ + ": " + os_error());
        }
        return {};
    }

    /// Closes the handle.
    void close_port() {
        if (handle_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
    }

    std::string name_;
    HANDLE handle_{INVALID_HANDLE_VALUE};
    u32 baud_{9600};
};

/// Reads a text property of a device, or an empty text.
std::wstring device_text(HDEVINFO set, SP_DEVINFO_DATA& data, DWORD property) {
    wchar_t buffer[1024] = {};
    if (!::SetupDiGetDeviceRegistryPropertyW(set, &data, property, nullptr, reinterpret_cast<BYTE*>(buffer),
                                             sizeof buffer - sizeof(wchar_t), nullptr)) {
        return {};
    }
    return buffer;
}

/// Reads a hexadecimal ID after a key such as "VID_" in a hardware ID, or 0.
u16 hex_after(const std::wstring& text, const wchar_t* key) {
    std::wstring upper = text;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   /// Makes a character upper case.
                   [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    const auto at = upper.find(key);
    if (at == std::wstring::npos) {
        return 0;
    }
    return static_cast<u16>(std::wcstoul(upper.c_str() + at + 4, nullptr, 16));
}

}  // namespace

/// Opens the COM port.
Result<std::unique_ptr<SerialPort>> open_serial_port(const std::string& path) {
    auto port = std::make_unique<WindowsSerialPort>(path);
    if (auto opened = port->open_port(); !opened.ok()) {
        return opened.error();
    }
    return std::unique_ptr<SerialPort>(std::move(port));
}

/// Walks the devices of the Ports class and reads their port names and USB IDs.
std::vector<SerialPortInfo> list_serial_ports() {
    std::vector<SerialPortInfo> ports;
    HDEVINFO set = ::SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) {
        return ports;
    }
    SP_DEVINFO_DATA data{};
    data.cbSize = sizeof data;
    for (DWORD i = 0; ::SetupDiEnumDeviceInfo(set, i, &data); ++i) {
        HKEY key = ::SetupDiOpenDevRegKey(set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) {
            continue;
        }
        wchar_t name[256] = {};
        DWORD size = sizeof name - sizeof(wchar_t);
        DWORD type = 0;
        const LONG got = ::RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<BYTE*>(name), &size);
        ::RegCloseKey(key);
        if (got != ERROR_SUCCESS || type != REG_SZ) {
            continue;
        }
        const auto hardware = device_text(set, data, SPDRP_HARDWAREID);
        SerialPortInfo info;
        info.path = narrow(name);
        info.description = narrow(device_text(set, data, SPDRP_FRIENDLYNAME));
        info.vendor_id = hex_after(hardware, L"VID_");
        info.product_id = hex_after(hardware, L"PID_");
        ports.push_back(std::move(info));
    }
    ::SetupDiDestroyDeviceInfoList(set);
    std::sort(ports.begin(), ports.end(),
              /// Orders the ports by name.
              [](const SerialPortInfo& a, const SerialPortInfo& b) { return a.path < b.path; });
    return ports;
}

}  // namespace dc::fs

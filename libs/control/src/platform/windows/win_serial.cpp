// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The serial ports of Windows: SetupAPI finds the COM ports, and the file functions open them.

#include <deckcast/control/serial.hpp>

#include "win_util.hpp"
// setupapi.h needs the types of windows.h.
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <vector>

namespace dc::control {

namespace {

using detail::Handle;
using detail::utf8;
using detail::wide;

/// GUID_DEVINTERFACE_COMPORT of the Windows SDK. A copy here needs no initguid.h.
constexpr GUID com_port_guid{0x86e0d1e0, 0x8089, 0x11d0, {0x9c, 0xe4, 0x08, 0x00, 0x3e, 0x30, 0x1f, 0x73}};

/// The longest time that a write waits for the device.
constexpr DWORD write_wait_ms = 1000;

/// An open COM port. The functions wait in the call, because only one thread uses a connection.
class WinSerial final : public SerialConnection {
public:
    /// Takes the open handle.
    explicit WinSerial(HANDLE port) noexcept : port_(port) {}

    /// Selects raw bytes.
    Result<void> configure() {
        DCB settings{};
        settings.DCBlength = sizeof settings;
        if (!::GetCommState(port_.get(), &settings)) {
            return Error{ErrorCode::io, "The device is not a serial port."};
        }
        settings.BaudRate = CBR_57600;
        settings.ByteSize = 8;
        settings.Parity = NOPARITY;
        settings.StopBits = ONESTOPBIT;
        settings.fBinary = TRUE;
        settings.fParity = FALSE;
        settings.fOutxCtsFlow = FALSE;
        settings.fOutxDsrFlow = FALSE;
        settings.fDsrSensitivity = FALSE;
        settings.fOutX = FALSE;
        settings.fInX = FALSE;
        settings.fNull = FALSE;
        settings.fAbortOnError = FALSE;
        if (!::SetCommState(port_.get(), &settings) || !set_read_time(0)) {
            return Error{ErrorCode::io, "Cannot set up the serial port."};
        }
        ::PurgeComm(port_.get(), PURGE_RXCLEAR | PURGE_TXCLEAR);
        return {};
    }

    /// Writes all the bytes in one call.
    Result<void> write(std::span<const u8> bytes) override {
        DWORD written = 0;
        if (!::WriteFile(port_.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)) {
            return Error{ErrorCode::io, "A write to the serial port failed."};
        }
        if (written != bytes.size()) {
            return Error{ErrorCode::io, "The serial port takes no data."};
        }
        return {};
    }

    /// Changes the read time first, when it is different from the time of the last call.
    Result<usize> read(std::span<u8> buffer, std::chrono::milliseconds time) override {
        DWORD got = 0;
        if (!set_read_time(static_cast<DWORD>(std::max<s64>(time.count(), 0))) ||
            !::ReadFile(port_.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            return Error{ErrorCode::io, "The serial port is not there now."};
        }
        return static_cast<usize>(got);
    }

private:
    /// Sets how long a read waits for the first byte. The Windows documentation gives the values: MAXDWORD in the first
    /// member, and in the second member when the read must wait.
    bool set_read_time(DWORD time_ms) {
        if (time_ms == read_time_) {
            return true;
        }
        COMMTIMEOUTS times{MAXDWORD, time_ms == 0 ? 0 : MAXDWORD, time_ms, 0, write_wait_ms};
        if (!::SetCommTimeouts(port_.get(), &times)) {
            return false;
        }
        read_time_ = time_ms;
        return true;
    }

    Handle port_;
    DWORD read_time_{MAXDWORD};  // No time was set.
};

/// The COM ports of Windows.
class WinSerialBackend final : public SerialBackend {
public:
    /// Gives each COM port that is present.
    Result<std::vector<SerialPortInfo>> ports() override {
        const HDEVINFO set =
            ::SetupDiGetClassDevsW(&com_port_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE) {
            return Error{ErrorCode::io, "Cannot list the serial ports."};
        }
        std::vector<SerialPortInfo> out;
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof device;
        for (DWORD i = 0; ::SetupDiEnumDeviceInfo(set, i, &device); ++i) {
            const std::string path = port_name(set, device);
            if (path.empty()) {
                continue;
            }
            const std::string name = property(set, device, SPDRP_FRIENDLYNAME);
            out.push_back(
                {path, name.empty() ? path : name, parse_hardware_id(property(set, device, SPDRP_HARDWAREID))});
        }
        ::SetupDiDestroyDeviceInfoList(set);
        return out;
    }

    /// Opens a port for this program only. The prefix is necessary for COM10 and higher numbers.
    Result<std::unique_ptr<SerialConnection>> open(const std::string& path) override {
        const HANDLE handle = ::CreateFileW((L"\\\\.\\" + wide(path)).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                            OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD error = ::GetLastError();
            const std::string what = "Cannot open the serial port " + path;
            if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION) {
                return Error{ErrorCode::conflict, what + ". A different program uses it."};
            }
            const bool gone = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
            return Error{gone ? ErrorCode::not_found : ErrorCode::io, what + " (error " + std::to_string(error) + ")."};
        }
        auto port = std::make_unique<WinSerial>(handle);
        if (const auto ready = port->configure(); !ready) {
            return ready.error();
        }
        return std::unique_ptr<SerialConnection>(std::move(port));
    }

private:
    /// Gives the name of a port, for example "COM3", from the registry key of the device.
    static std::string port_name(HDEVINFO set, SP_DEVINFO_DATA& device) {
        const HKEY key = ::SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) {
            return {};
        }
        std::array<wchar_t, 64> text{};
        auto size = static_cast<DWORD>((text.size() - 1) * sizeof(wchar_t));
        const LSTATUS result =
            ::RegQueryValueExW(key, L"PortName", nullptr, nullptr, reinterpret_cast<BYTE*>(text.data()), &size);
        ::RegCloseKey(key);
        return result == ERROR_SUCCESS ? utf8(text.data()) : std::string();
    }

    /// Gives a text property of a device. For a list of texts it gives the first one.
    static std::string property(HDEVINFO set, SP_DEVINFO_DATA& device, DWORD which) {
        std::array<wchar_t, 512> text{};
        const auto size = static_cast<DWORD>((text.size() - 1) * sizeof(wchar_t));
        if (!::SetupDiGetDeviceRegistryPropertyW(set, &device, which, nullptr, reinterpret_cast<BYTE*>(text.data()),
                                                 size, nullptr)) {
            return {};
        }
        return utf8(text.data());
    }
};

}  // namespace

/// Gives the COM ports of Windows.
std::unique_ptr<SerialBackend> make_system_serial_backend() {
    return std::make_unique<WinSerialBackend>();
}

}  // namespace dc::control

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive.hpp>

#include <deckcast/base/types.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// clang-format off: winioctl.h gives CTL_CODE, which ntddscsi.h needs; WIN32_LEAN_AND_MEAN leaves it out.
#include <winioctl.h>
#include <ntddscsi.h>
// clang-format on

#include <cstddef>
#include <cstring>
#include <limits>

namespace dc::cd {

namespace {

/// The pass-through request with room for the sense data after it.
struct PassThrough {
    SCSI_PASS_THROUGH_DIRECT header;  ///< The request.
    ULONG filler;                     ///< Aligns the sense data.
    UCHAR sense[32];                  ///< The sense data of a refused command.
};

/// Sends SCSI commands with IOCTL_SCSI_PASS_THROUGH_DIRECT (SPTI). It needs no administrator
/// rights for CD drives.
class SptiTransport final : public ScsiTransport {
public:
    /// Takes an open device handle.
    explicit SptiTransport(HANDLE handle) noexcept : handle_(handle) {}

    /// Closes the device.
    ~SptiTransport() override { ::CloseHandle(handle_); }

    SptiTransport(const SptiTransport&) = delete;
    SptiTransport& operator=(const SptiTransport&) = delete;

    /// Sends a command with SPTI.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                               std::chrono::milliseconds timeout) override {
        if (data.size() > std::numeric_limits<ULONG>::max()) {
            return fail(ErrorCode::invalid_argument, "The SCSI data buffer is too large");
        }
        PassThrough request{};
        request.header.Length = static_cast<USHORT>(sizeof(SCSI_PASS_THROUGH_DIRECT));
        request.header.CdbLength = static_cast<UCHAR>(cdb.size);
        request.header.SenseInfoLength = static_cast<UCHAR>(sizeof(request.sense));
        request.header.SenseInfoOffset = static_cast<ULONG>(offsetof(PassThrough, sense));
        request.header.DataIn = direction == DataDirection::from_device ? SCSI_IOCTL_DATA_IN
                                : direction == DataDirection::to_device ? SCSI_IOCTL_DATA_OUT
                                                                        : SCSI_IOCTL_DATA_UNSPECIFIED;
        request.header.DataTransferLength = static_cast<ULONG>(data.size());
        request.header.DataBuffer = data.empty() ? nullptr : data.data();
        const auto seconds = (timeout.count() + 999) / 1000;
        request.header.TimeOutValue = static_cast<ULONG>(seconds < 1 ? 1 : seconds);
        std::memcpy(request.header.Cdb, cdb.bytes.data(), cdb.size);
        DWORD returned = 0;
        const auto size = static_cast<DWORD>(sizeof(request));
        if (::DeviceIoControl(handle_, IOCTL_SCSI_PASS_THROUGH_DIRECT, &request, size, &request, size, &returned,
                              nullptr) == 0) {
            return fail(ErrorCode::io,
                        "IOCTL_SCSI_PASS_THROUGH_DIRECT failed with error " + std::to_string(::GetLastError()));
        }
        ScsiStatus status;
        status.status = request.header.ScsiStatus;
        status.transferred = request.header.DataTransferLength;
        if (status.status != 0) {
            const auto* sense = reinterpret_cast<const u8*>(request.sense);
            if (auto parsed = parse_sense(std::span<const u8>(sense, sizeof(request.sense))); parsed.ok()) {
                status.sense = parsed.value();
            }
        }
        return status;
    }

private:
    HANDLE handle_;
};

/// Gives the device path of a drive letter: "D:" or "D" becomes "\\.\D:".
std::wstring device_path(const std::string& device) {
    std::wstring path = L"\\\\.\\";
    if (!device.empty()) {
        path += static_cast<wchar_t>(device[0]);
    }
    path += L':';
    return path;
}

}  // namespace

/// Opens the SPTI transport of a drive letter.
Result<std::unique_ptr<ScsiTransport>> open_scsi_transport(const std::string& device) {
    if (device.empty() || device.size() > 3 || ((device[0] | 0x20) < 'a' || (device[0] | 0x20) > 'z')) {
        return fail(ErrorCode::invalid_argument, "Give a drive letter, for example \"D:\"");
    }
    const std::wstring root = std::wstring(1, static_cast<wchar_t>(device[0])) + L":\\";
    if (::GetDriveTypeW(root.c_str()) != DRIVE_CDROM) {
        return fail(ErrorCode::not_found, device + " is not a CD drive");
    }
    HANDLE handle = ::CreateFileW(device_path(device).c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return fail(ErrorCode::io, "Cannot open " + device + ": error " + std::to_string(::GetLastError()));
    }
    return std::unique_ptr<ScsiTransport>(std::make_unique<SptiTransport>(handle));
}

/// Lists the CD drives: the drive letters of type DRIVE_CDROM.
std::vector<std::string> list_cd_drives() {
    std::vector<std::string> drives;
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1UL << i)) == 0) {
            continue;
        }
        const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
        if (::GetDriveTypeW(root) == DRIVE_CDROM) {
            drives.push_back(std::string(1, static_cast<char>('A' + i)) + ":");
        }
    }
    return drives;
}

}  // namespace dc::cd

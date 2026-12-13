// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Windows: the drives are the drive letters. GetDriveTypeW() gives removable and fixed drives, and the
// storage property of the device gives the bus: a USB hard disk is a fixed drive on the USB bus.

#include <deckcast/fs/drives.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <winioctl.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>

namespace dc::fs {

namespace {

/// Sets the error mode of the thread so that a drive with no medium does not open a dialog, and
/// sets the old mode again at the end of the scope.
class QuietErrors {
public:
    /// Sets the quiet error mode.
    QuietErrors() noexcept { ::SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &old_); }
    /// Sets the old error mode again.
    ~QuietErrors() { ::SetThreadErrorMode(old_, nullptr); }
    QuietErrors(const QuietErrors&) = delete;
    QuietErrors& operator=(const QuietErrors&) = delete;

private:
    DWORD old_{0};
};

/// Gives UTF-8 text from wide text.
std::string utf8(const wchar_t* text) {
    return path_to_utf8(std::filesystem::path(text));
}

/// Tells if the device of a drive letter is on a bus that a person removes: USB, SD, MMC or FireWire.
bool on_removable_bus(wchar_t letter) {
    const std::array<wchar_t, 7> device{L'\\', L'\\', L'.', L'\\', letter, L':', 0};
    HANDLE handle =
        ::CreateFileW(device.data(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    alignas(STORAGE_DEVICE_DESCRIPTOR) std::array<u8, 1024> buffer{};
    DWORD returned = 0;
    const BOOL ok = ::DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer.data(),
                                      static_cast<DWORD>(buffer.size()), &returned, nullptr);
    ::CloseHandle(handle);
    if (!ok || returned < FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties)) {
        return false;
    }
    const auto* descriptor = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer.data());
    switch (descriptor->BusType) {
        case BusTypeUsb:
        case BusTypeSd:
        case BusTypeMmc:
        case BusType1394: return true;
        default: return descriptor->RemovableMedia != FALSE;
    }
}

}  // namespace

/// Gives the volumes that the computer has mounted now.
Result<std::vector<Drive>> list_drives() {
    const QuietErrors quiet;
    std::vector<Drive> drives;
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (DWORD{1} << i)) == 0) {
            continue;
        }
        const wchar_t letter = static_cast<wchar_t>(L'A' + i);
        const std::array<wchar_t, 4> root{letter, L':', L'\\', 0};
        const UINT type = ::GetDriveTypeW(root.data());
        if (type != DRIVE_REMOVABLE && type != DRIVE_FIXED) {
            continue;  // Network shares, optical discs and RAM disks are not in the list.
        }
        std::array<wchar_t, MAX_PATH + 1> label{};
        std::array<wchar_t, MAX_PATH + 1> file_system{};
        DWORD serial = 0;
        DWORD max_name = 0;
        DWORD flags = 0;
        if (!::GetVolumeInformationW(root.data(), label.data(), static_cast<DWORD>(label.size()), &serial, &max_name,
                                     &flags, file_system.data(), static_cast<DWORD>(file_system.size()))) {
            continue;  // A card reader with no card.
        }
        Drive drive;
        drive.root = utf8(root.data());
        drive.label = utf8(label.data());
        drive.file_system = utf8(file_system.data());
        std::array<char, 16> id{};
        std::snprintf(id.data(), id.size(), "%04X-%04X", static_cast<unsigned>(serial >> 16),
                      static_cast<unsigned>(serial & 0xFFFF));
        drive.volume_id = id.data();
        drive.read_only = (flags & FILE_READ_ONLY_VOLUME) != 0;
        std::array<wchar_t, MAX_PATH + 1> volume{};
        if (::GetVolumeNameForVolumeMountPointW(root.data(), volume.data(), static_cast<DWORD>(volume.size()))) {
            drive.device = utf8(volume.data());
        }
        drive.removable = type == DRIVE_REMOVABLE || on_removable_bus(letter);
        ULARGE_INTEGER available{};
        ULARGE_INTEGER total{};
        if (::GetDiskFreeSpaceExW(root.data(), &available, &total, nullptr)) {
            drive.total_bytes = total.QuadPart;
            drive.free_bytes = available.QuadPart;
        }
        drives.push_back(std::move(drive));
    }
    return drives;
}

}  // namespace dc::fs

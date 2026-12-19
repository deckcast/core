// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::fs {

namespace {

/// The largest physical drive number that the list tries.
constexpr int max_drive_number = 32;

/// Closes a handle at the end of a scope.
class Handle {
public:
    /// Takes a handle. INVALID_HANDLE_VALUE means no handle.
    explicit Handle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}

    /// Closes the handle.
    ~Handle() {
        if (valid()) {
            CloseHandle(handle_);
        }
    }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    /// Takes the handle of another holder.
    Handle(Handle&& other) noexcept : handle_(other.handle_) { other.handle_ = INVALID_HANDLE_VALUE; }

    Handle& operator=(Handle&&) = delete;

    /// Gives the handle.
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }

    /// Tells if the holder has a handle.
    [[nodiscard]] bool valid() const noexcept { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }

private:
    HANDLE handle_;
};

/// Gives the text of a Windows error.
std::string error_text(DWORD code) {
    char buffer[256] = {};
    const DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, buffer,
                                   sizeof buffer, nullptr);
    std::string text(buffer, n);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.')) {
        text.pop_back();
    }
    return text.empty() ? "error " + std::to_string(code) : text;
}

/// Gives the device name of a physical drive number.
std::string drive_name(int number) {
    return "\\\\.\\PhysicalDrive" + std::to_string(number);
}

/// Gives the physical drive number of a volume (a letter such as 'E'), or nothing for a volume on more than
/// one drive or a volume that does not answer.
std::optional<DWORD> disk_of_volume(char letter) {
    const std::string path = std::string("\\\\.\\") + letter + ":";
    Handle volume(CreateFileA(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!volume.valid()) {
        return std::nullopt;
    }
    VOLUME_DISK_EXTENTS extents{};
    DWORD returned = 0;
    if (!DeviceIoControl(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof extents,
                         &returned, nullptr) ||
        extents.NumberOfDiskExtents != 1) {
        return std::nullopt;
    }
    return extents.Extents[0].DiskNumber;
}

/// Gives the letters of the volumes on a physical drive.
std::vector<char> letters_of_disk(DWORD disk) {
    std::vector<char> letters;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1U << i)) == 0) {
            continue;
        }
        const char letter = static_cast<char>('A' + i);
        if (disk_of_volume(letter) == disk) {
            letters.push_back(letter);
        }
    }
    return letters;
}

/// Gives the physical drive number of the system volume (the Windows folder).
std::optional<DWORD> system_disk() {
    char folder[MAX_PATH] = {};
    if (GetSystemWindowsDirectoryA(folder, MAX_PATH) == 0) {
        return std::nullopt;
    }
    return disk_of_volume(folder[0]);
}

/// Reads a string at an offset of a STORAGE_DEVICE_DESCRIPTOR, without the spaces at its end.
std::string descriptor_text(const std::vector<BYTE>& buffer, DWORD offset) {
    if (offset == 0 || offset >= buffer.size()) {
        return {};
    }
    std::string text(reinterpret_cast<const char*>(buffer.data() + offset));
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    while (!text.empty() && text.front() == ' ') {
        text.erase(text.begin());
    }
    return text;
}

/// Reads the facts of one physical drive. A drive that is not removable, or has no medium, gives nothing.
std::optional<RemovableDrive> read_drive(int number) {
    Handle disk(CreateFileA(drive_name(number).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            0, nullptr));
    if (!disk.valid()) {
        return std::nullopt;
    }
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    std::vector<BYTE> buffer(1024);
    DWORD returned = 0;
    if (!DeviceIoControl(disk.get(), IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, buffer.data(),
                         static_cast<DWORD>(buffer.size()), &returned, nullptr)) {
        return std::nullopt;
    }
    const auto* descriptor = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer.data());
    RemovableDrive drive;
    drive.device = drive_name(number);
    switch (descriptor->BusType) {
        case BusTypeUsb: drive.bus = DriveBus::usb; break;
        case BusTypeSd:
        case BusTypeMmc: drive.bus = DriveBus::sd; break;
        default: drive.bus = descriptor->RemovableMedia ? DriveBus::other : DriveBus::unknown; break;
    }
    if (drive.bus == DriveBus::unknown) {
        return std::nullopt;
    }
    const std::string vendor = descriptor_text(buffer, descriptor->VendorIdOffset);
    const std::string product = descriptor_text(buffer, descriptor->ProductIdOffset);
    drive.model = vendor.empty() ? product : (product.empty() ? vendor : vendor + " " + product);
    // The handle has no read access, so that the list works without administrator rights.
    // IOCTL_DISK_GET_LENGTH_INFO needs read access and fails here; IOCTL_DISK_GET_DRIVE_GEOMETRY_EX does not.
    // It fails when the drive has no medium (an empty card reader).
    DISK_GEOMETRY_EX geometry{};
    if (!DeviceIoControl(disk.get(), IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geometry, sizeof geometry,
                         &returned, nullptr) ||
        geometry.DiskSize.QuadPart <= 0) {
        return std::nullopt;
    }
    drive.size = static_cast<u64>(geometry.DiskSize.QuadPart);
    if (geometry.Geometry.BytesPerSector >= 512) {
        drive.sector_size = geometry.Geometry.BytesPerSector;
    }
    for (const char letter : letters_of_disk(static_cast<DWORD>(number))) {
        drive.volumes.push_back(std::string(1, letter) + ":");
    }
    return drive;
}

/// A whole physical drive, with the locked volumes that are on it.
class WindowsDrive final : public RawDrive {
public:
    /// Keeps the drive and the locked volumes.
    WindowsDrive(Handle disk, std::vector<Handle> volumes, u64 size, u32 sector_size, DriveAccess access) noexcept
        : disk_(std::move(disk)),
          volumes_(std::move(volumes)),
          size_(size),
          sector_size_(sector_size),
          access_(access) {}

    /// For a drive open for writes, asks Windows to read the partition table again. Then closes the drive and
    /// unlocks the volumes.
    ~WindowsDrive() override {
        if (access_ == DriveAccess::read_only) {
            return;
        }
        DWORD returned = 0;
        (void)FlushFileBuffers(disk_.get());
        (void)DeviceIoControl(disk_.get(), IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0, &returned, nullptr);
        for (auto& volume : volumes_) {
            (void)DeviceIoControl(volume.get(), FSCTL_UNLOCK_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr);
        }
    }

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }

    /// Writes through an aligned buffer, because the drive is open without the system cache.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        if (access_ == DriveAccess::read_only) {
            return fail(ErrorCode::unsupported, "The drive is open for reads only");
        }
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        for (usize done = 0; done < data.size();) {
            const usize part = std::min<usize>(data.size() - done, buffer_bytes);
            std::memcpy(buffer(), data.data() + done, part);
            if (auto moved = seek(offset + done); !moved.ok()) {
                return moved;
            }
            DWORD written = 0;
            if (!WriteFile(disk_.get(), buffer(), static_cast<DWORD>(part), &written, nullptr) || written != part) {
                return fail(ErrorCode::io, "Cannot write the drive: " + error_text(GetLastError()));
            }
            done += part;
        }
        return {};
    }

    /// Reads through an aligned buffer.
    Result<void> read(u64 offset, std::span<u8> data) override {
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        for (usize done = 0; done < data.size();) {
            const usize part = std::min<usize>(data.size() - done, buffer_bytes);
            if (auto moved = seek(offset + done); !moved.ok()) {
                return moved;
            }
            DWORD read_bytes = 0;
            if (!ReadFile(disk_.get(), buffer(), static_cast<DWORD>(part), &read_bytes, nullptr) ||
                read_bytes != part) {
                return fail(ErrorCode::io, "Cannot read the drive: " + error_text(GetLastError()));
            }
            std::memcpy(data.data() + done, buffer(), part);
            done += part;
        }
        return {};
    }

    /// Writes the cache of the drive.
    Result<void> flush() override {
        if (!FlushFileBuffers(disk_.get())) {
            return fail(ErrorCode::io, "Cannot write the cache to the drive: " + error_text(GetLastError()));
        }
        return {};
    }

private:
    /// The size of the aligned buffer: 1 MiB.
    static constexpr usize buffer_bytes = 1U << 20U;

    /// Moves the file pointer of the drive.
    Result<void> seek(u64 offset) {
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(disk_.get(), to, nullptr, FILE_BEGIN)) {
            return fail(ErrorCode::io, "Cannot move on the drive: " + error_text(GetLastError()));
        }
        return {};
    }

    /// Gives the aligned buffer, made at the first use (VirtualAlloc gives page-aligned memory).
    u8* buffer() {
        if (buffer_ == nullptr) {
            buffer_.reset(
                static_cast<u8*>(VirtualAlloc(nullptr, buffer_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)));
        }
        return buffer_.get();
    }

    /// Frees the memory of VirtualAlloc.
    struct PageDeleter {
        /// Frees the memory.
        void operator()(u8* p) const noexcept { VirtualFree(p, 0, MEM_RELEASE); }
    };

    Handle disk_;
    std::vector<Handle> volumes_;
    u64 size_;
    u32 sector_size_;
    DriveAccess access_;
    std::unique_ptr<u8, PageDeleter> buffer_;
};

}  // namespace

/// Tries each physical drive number and keeps the removable drives that are not the system drive.
std::vector<RemovableDrive> list_removable_drives() {
    std::vector<RemovableDrive> drives;
    const auto system = system_disk();
    for (int number = 0; number < max_drive_number; ++number) {
        if (system && *system == static_cast<DWORD>(number)) {
            continue;
        }
        if (auto drive = read_drive(number)) {
            drives.push_back(std::move(*drive));
        }
    }
    return drives;
}

/// Locks and dismounts each volume of the drive, then opens the drive without the system cache. For reads only, it
/// keeps the volumes mounted.
Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device, DriveAccess access) {
    std::optional<RemovableDrive> found;
    for (auto& drive : list_removable_drives()) {
        if (drive.device == device) {
            found = std::move(drive);
        }
    }
    if (!found) {
        return fail(ErrorCode::conflict, device + " is not a removable drive, or it is the system drive");
    }
    std::vector<Handle> volumes;
    const bool write = access == DriveAccess::read_write;
    // For reads only, the volumes stay mounted: the loop has no volume.
    if (!write) {
        found->volumes.clear();
    }
    for (const auto& letter : found->volumes) {
        const std::string path = "\\\\.\\" + letter;
        Handle volume(CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, 0, nullptr));
        if (!volume.valid()) {
            return fail(ErrorCode::io, "Cannot open the volume " + letter + ": " + error_text(GetLastError()));
        }
        DWORD returned = 0;
        if (!DeviceIoControl(volume.get(), FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr)) {
            return fail(ErrorCode::conflict, "Cannot lock the volume " + letter + ": another program uses it");
        }
        if (!DeviceIoControl(volume.get(), FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr)) {
            return fail(ErrorCode::conflict,
                        "Cannot dismount the volume " + letter + ": " + error_text(GetLastError()));
        }
        volumes.push_back(std::move(volume));
    }
    Handle disk(CreateFileA(device.c_str(), write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            FILE_FLAG_NO_BUFFERING | (write ? FILE_FLAG_WRITE_THROUGH : 0), nullptr));
    if (!disk.valid()) {
        const DWORD code = GetLastError();
        return fail(code == ERROR_ACCESS_DENIED ? ErrorCode::io : ErrorCode::not_found,
                    "Cannot open " + device + ": " + error_text(code) +
                        (code == ERROR_ACCESS_DENIED ? ". Run Dub as administrator" : ""));
    }
    return std::unique_ptr<RawDrive>(
        std::make_unique<WindowsDrive>(std::move(disk), std::move(volumes), found->size, found->sector_size, access));
}

}  // namespace dc::fs

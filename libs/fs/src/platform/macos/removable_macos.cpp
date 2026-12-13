// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/storage/IOMedia.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs {

namespace {

/// The time to wait for Disk Arbitration to unmount a drive.
constexpr s64 disk_arbitration_seconds = 30;

/// Releases a Core Foundation object at the end of a scope.
template <class T>
class CfHolder {
public:
    /// Takes an object. nullptr means no object.
    explicit CfHolder(T object = nullptr) noexcept : object_(object) {}

    /// Releases the object.
    ~CfHolder() {
        if (object_ != nullptr) {
            CFRelease(object_);
        }
    }

    CfHolder(const CfHolder&) = delete;
    CfHolder& operator=(const CfHolder&) = delete;

    /// Gives the object.
    [[nodiscard]] T get() const noexcept { return object_; }

private:
    T object_;
};

/// Gives a string of a dictionary, or "".
std::string dictionary_string(CFDictionaryRef dictionary, CFStringRef key) {
    const auto value = static_cast<CFStringRef>(CFDictionaryGetValue(dictionary, key));
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
        return {};
    }
    char text[256] = {};
    if (!CFStringGetCString(value, text, sizeof text, kCFStringEncodingUTF8)) {
        return {};
    }
    std::string out(text);
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Gives a boolean of a dictionary, or a default.
bool dictionary_bool(CFDictionaryRef dictionary, CFStringRef key, bool fallback) {
    const auto value = static_cast<CFBooleanRef>(CFDictionaryGetValue(dictionary, key));
    if (value == nullptr || CFGetTypeID(value) != CFBooleanGetTypeID()) {
        return fallback;
    }
    return CFBooleanGetValue(value) != 0;
}

/// Gives a number of a dictionary, or 0.
u64 dictionary_number(CFDictionaryRef dictionary, CFStringRef key) {
    const auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(dictionary, key));
    long long number = 0;
    if (value == nullptr || CFGetTypeID(value) != CFNumberGetTypeID() ||
        !CFNumberGetValue(value, kCFNumberLongLongType, &number) || number < 0) {
        return 0;
    }
    return static_cast<u64>(number);
}

/// Gives the BSD names of the whole disks (IOMedia with Whole = true).
std::vector<std::string> whole_disks() {
    std::vector<std::string> names;
    CFMutableDictionaryRef matching = IOServiceMatching(kIOMediaClass);
    if (matching == nullptr) {
        return names;
    }
    CFDictionarySetValue(matching, CFSTR(kIOMediaWholeKey), kCFBooleanTrue);
    io_iterator_t iterator = 0;
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, matching, &iterator) != KERN_SUCCESS) {
        return names;
    }
    while (const io_object_t media = IOIteratorNext(iterator)) {
        CfHolder<CFTypeRef> name(IORegistryEntryCreateCFProperty(media, CFSTR(kIOBSDNameKey), kCFAllocatorDefault, 0));
        if (name.get() != nullptr && CFGetTypeID(name.get()) == CFStringGetTypeID()) {
            char text[64] = {};
            if (CFStringGetCString(static_cast<CFStringRef>(name.get()), text, sizeof text, kCFStringEncodingUTF8)) {
                names.emplace_back(text);
            }
        }
        IOObjectRelease(media);
    }
    IOObjectRelease(iterator);
    return names;
}

/// Gives the whole disk of a BSD device such as "/dev/disk4s1" ("disk4"), or "".
std::string whole_of(const std::string& device) {
    std::string name = device.rfind("/dev/", 0) == 0 ? device.substr(5) : device;
    if (name.rfind("disk", 0) != 0) {
        return {};
    }
    const auto slice = name.find('s', 4);
    return slice == std::string::npos ? name : name.substr(0, slice);
}

/// The result of a Disk Arbitration request, and a semaphore that the callback signals.
struct DiskRequest {
    dispatch_semaphore_t done{nullptr};  ///< Signalled when the request is complete.
    DAReturn status{kDAReturnSuccess};   ///< The status of the request.
};

/// Receives the result of an unmount and signals the waiting thread.
void request_done(DADiskRef /*disk*/, DADissenterRef dissenter, void* context) {
    auto* request = static_cast<DiskRequest*>(context);
    request->status = dissenter == nullptr ? kDAReturnSuccess : DADissenterGetStatus(dissenter);
    dispatch_semaphore_signal(request->done);
}

/// Unmounts all volumes of a whole disk with Disk Arbitration. A disk with no mounted volume is not an error.
Result<void> unmount_whole(const std::string& name) {
    CfHolder<DASessionRef> session(DASessionCreate(kCFAllocatorDefault));
    if (session.get() == nullptr) {
        return fail(ErrorCode::io, "Cannot start a Disk Arbitration session");
    }
    dispatch_queue_t queue = dispatch_queue_create("org.deckcast.fs.removable", DISPATCH_QUEUE_SERIAL);
    DASessionSetDispatchQueue(session.get(), queue);
    CfHolder<DADiskRef> disk(DADiskCreateFromBSDName(kCFAllocatorDefault, session.get(), name.c_str()));
    if (disk.get() == nullptr) {
        DASessionSetDispatchQueue(session.get(), nullptr);
        dispatch_release(queue);
        return fail(ErrorCode::not_found, "Disk Arbitration does not know " + name);
    }
    // The request is on the heap: when the wait stops at the time limit, the callback can still come later.
    auto* request = new DiskRequest;
    request->done = dispatch_semaphore_create(0);
    DADiskUnmount(disk.get(), kDADiskUnmountOptionWhole, request_done, request);
    const auto deadline = dispatch_time(DISPATCH_TIME_NOW, disk_arbitration_seconds * static_cast<s64>(NSEC_PER_SEC));
    DAReturn status = kDAReturnBusy;
    if (dispatch_semaphore_wait(request->done, deadline) == 0) {
        status = request->status;
        dispatch_release(request->done);
        delete request;
    }
    DASessionSetDispatchQueue(session.get(), nullptr);
    dispatch_release(queue);
    if (status != kDAReturnSuccess && status != kDAReturnNotMounted) {
        return fail(ErrorCode::conflict, "Cannot unmount " + name +
                                             ": another program uses it (Disk Arbitration status " +
                                             std::to_string(status) + ")");
    }
    return {};
}

/// A whole disk through its raw device.
class MacDrive final : public RawDrive {
public:
    /// Keeps the open raw device, its size and its sector size.
    MacDrive(int fd, u64 size, u32 sector_size) noexcept : fd_(fd), size_(size), sector_size_(sector_size) {}

    /// Closes the device.
    ~MacDrive() override { ::close(fd_); }

    MacDrive(const MacDrive&) = delete;
    MacDrive& operator=(const MacDrive&) = delete;

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }

    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return sector_size_; }

    /// Writes with pwrite until all bytes are written.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        for (usize done = 0; done < data.size();) {
            const ssize_t n = ::pwrite(fd_, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return fail(ErrorCode::io, std::string("Cannot write the drive: ") + std::strerror(errno));
            }
            done += static_cast<usize>(n);
        }
        return {};
    }

    /// Reads with pread until all bytes are read.
    Result<void> read(u64 offset, std::span<u8> data) override {
        if (auto checked = check_raw_range(offset, data.size(), sector_size_, size_); !checked.ok()) {
            return checked;
        }
        for (usize done = 0; done < data.size();) {
            const ssize_t n = ::pread(fd_, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return fail(ErrorCode::io, std::string("Cannot read the drive: ") + std::strerror(errno));
            }
            done += static_cast<usize>(n);
        }
        return {};
    }

    /// Asks the drive to write its cache.
    Result<void> flush() override {
        if (::ioctl(fd_, DKIOCSYNCHRONIZECACHE) != 0 && ::fsync(fd_) != 0) {
            return fail(ErrorCode::io, std::string("Cannot write the cache to the drive: ") + std::strerror(errno));
        }
        return {};
    }

private:
    int fd_;
    u64 size_;
    u32 sector_size_;
};

}  // namespace

/// Reads the Disk Arbitration description of each whole disk, and keeps the removable and external disks.
std::vector<RemovableDrive> list_removable_drives() {
    std::vector<RemovableDrive> drives;
    CfHolder<DASessionRef> session(DASessionCreate(kCFAllocatorDefault));
    if (session.get() == nullptr) {
        return drives;
    }
    // The disk of the root volume is the system drive.
    struct statfs root {};
    const std::string system = ::statfs("/", &root) == 0 ? whole_of(root.f_mntfromname) : std::string();
    struct statfs* mounts = nullptr;
    const int mount_count = ::getmntinfo(&mounts, MNT_NOWAIT);
    for (const auto& name : whole_disks()) {
        if (name == system) {
            continue;
        }
        CfHolder<DADiskRef> disk(DADiskCreateFromBSDName(kCFAllocatorDefault, session.get(), name.c_str()));
        if (disk.get() == nullptr) {
            continue;
        }
        CfHolder<CFDictionaryRef> description(DADiskCopyDescription(disk.get()));
        if (description.get() == nullptr) {
            continue;
        }
        const CFDictionaryRef d = description.get();
        const bool internal = dictionary_bool(d, kDADiskDescriptionDeviceInternalKey, true);
        const bool removable = dictionary_bool(d, kDADiskDescriptionMediaRemovableKey, false) ||
                               dictionary_bool(d, kDADiskDescriptionMediaEjectableKey, false);
        const std::string protocol = dictionary_string(d, kDADiskDescriptionDeviceProtocolKey);
        const bool virtual_disk = protocol == "Virtual Interface" || protocol == "Disk Image";
        if (virtual_disk || (internal && !removable) ||
            dictionary_string(d, kDADiskDescriptionMediaKindKey) == "IOCDMedia") {
            continue;
        }
        RemovableDrive drive;
        drive.device = name;
        drive.bus = protocol == "USB"                                  ? DriveBus::usb
                    : protocol == "Secure Digital" || protocol == "SD" ? DriveBus::sd
                    : removable || !internal                           ? DriveBus::other
                                                                       : DriveBus::unknown;
        drive.size = dictionary_number(d, kDADiskDescriptionMediaSizeKey);
        const u64 block = dictionary_number(d, kDADiskDescriptionMediaBlockSizeKey);
        drive.sector_size = block >= 512 ? static_cast<u32>(block) : 512;
        const std::string vendor = dictionary_string(d, kDADiskDescriptionDeviceVendorKey);
        const std::string model = dictionary_string(d, kDADiskDescriptionDeviceModelKey);
        drive.model = vendor.empty() ? model : (model.empty() ? vendor : vendor + " " + model);
        if (drive.size == 0) {
            continue;
        }
        for (int i = 0; i < mount_count; ++i) {
            if (whole_of(mounts[i].f_mntfromname) == name) {
                drive.volumes.emplace_back(mounts[i].f_mntonname);
            }
        }
        drives.push_back(std::move(drive));
    }
    return drives;
}

/// Unmounts the volumes of the disk and opens its raw device.
Result<std::unique_ptr<RawDrive>> open_removable_drive(const std::string& device) {
    const std::string name = device.rfind("/dev/", 0) == 0 ? device.substr(5) : device;
    std::optional<RemovableDrive> found;
    for (auto& drive : list_removable_drives()) {
        if (drive.device == name) {
            found = std::move(drive);
        }
    }
    if (!found) {
        return fail(ErrorCode::conflict, device + " is not a removable drive, or it is the system drive");
    }
    if (auto unmounted = unmount_whole(name); !unmounted.ok()) {
        return unmounted.error();
    }
    const std::string raw = "/dev/r" + name;
    const int fd = ::open(raw.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (errno == EBUSY) {
            return fail(ErrorCode::conflict, raw + " is in use");
        }
        return fail(ErrorCode::io, "Cannot open " + raw + ": " + std::strerror(errno) +
                                       (errno == EACCES || errno == EPERM ? ". Dub needs administrator rights" : ""));
    }
    u64 count = 0;
    u32 block = 0;
    if (::ioctl(fd, DKIOCGETBLOCKCOUNT, &count) != 0 || ::ioctl(fd, DKIOCGETBLOCKSIZE, &block) != 0 || block == 0) {
        ::close(fd);
        return fail(ErrorCode::io, "Cannot read the size of " + raw);
    }
    return std::unique_ptr<RawDrive>(std::make_unique<MacDrive>(fd, count * block, block));
}

}  // namespace dc::fs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/drive.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/scsi/SCSITaskLib.h>
#include <dispatch/dispatch.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace dc::cd {

namespace {

/// The prefix of the device names that list_cd_drives() gives: "iokit:" and the registry entry ID in hex.
constexpr const char* registry_prefix = "iokit:";

/// The time to wait for Disk Arbitration to unmount or mount a disc.
constexpr std::int64_t disk_arbitration_seconds = 30;

/// Releases an IOKit object at the end of a scope.
class IoObject {
public:
    /// Takes an object. 0 means no object.
    explicit IoObject(io_object_t object = 0) noexcept : object_(object) {}

    /// Releases the object.
    ~IoObject() { reset(); }

    IoObject(const IoObject&) = delete;
    IoObject& operator=(const IoObject&) = delete;

    /// Takes the object of another holder.
    IoObject(IoObject&& other) noexcept : object_(std::exchange(other.object_, 0)) {}

    IoObject& operator=(IoObject&&) = delete;

    /// Gives the object.
    [[nodiscard]] io_object_t get() const noexcept { return object_; }

    /// Gives the object and stops holding it.
    [[nodiscard]] io_object_t release() noexcept { return std::exchange(object_, 0); }

    /// Releases the object and holds another one.
    void reset(io_object_t object = 0) noexcept {
        if (object_ != 0) {
            IOObjectRelease(object_);
        }
        object_ = object;
    }

private:
    io_object_t object_;
};

/// Releases a Core Foundation object at the end of a scope.
class CfObject {
public:
    /// Takes an object that the caller owns. nullptr means no object.
    explicit CfObject(CFTypeRef object = nullptr) noexcept : object_(object) {}

    /// Releases the object.
    ~CfObject() {
        if (object_ != nullptr) {
            CFRelease(object_);
        }
    }

    CfObject(const CfObject&) = delete;
    CfObject& operator=(const CfObject&) = delete;

    /// Gives the object.
    [[nodiscard]] CFTypeRef get() const noexcept { return object_; }

private:
    CFTypeRef object_;
};

/// Gives a CFString as UTF-8 text. It gives an empty string when the object is not a string.
std::string to_utf8(CFTypeRef value) {
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
        return {};
    }
    const auto text = static_cast<CFStringRef>(value);
    const CFIndex length = CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
    std::string out(static_cast<std::size_t>(length), '\0');
    if (CFStringGetCString(text, out.data(), length, kCFStringEncodingUTF8) == 0) {
        return {};
    }
    out.resize(std::strlen(out.c_str()));
    return out;
}

/// Tells if a registry entry is an authoring device: a CD or DVD drive that takes MMC commands from user programs.
bool is_authoring_device(io_registry_entry_t entry) {
    const CfObject category(
        IORegistryEntryCreateCFProperty(entry, CFSTR(kIOPropertySCSITaskDeviceCategory), kCFAllocatorDefault, 0));
    return category.get() != nullptr && CFEqual(category.get(), CFSTR(kIOPropertySCSITaskAuthoringDevice));
}

/// Gives the registry entry ID of an entry as a device name, for example "iokit:0x100000a3c".
std::string device_name(io_registry_entry_t entry) {
    std::uint64_t id = 0;
    if (IORegistryEntryGetRegistryEntryID(entry, &id) != KERN_SUCCESS) {
        return {};
    }
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%s0x%llx", registry_prefix, static_cast<unsigned long long>(id));
    return text.data();
}

/// Gives the BSD name of the disc in a drive, for example "disk4". It gives an empty string when the
/// drive has no disc that the system knows as a disk, for example a blank disc.
std::string disc_bsd_name(io_registry_entry_t drive) {
    const CfObject name(IORegistryEntrySearchCFProperty(drive, kIOServicePlane, CFSTR(kIOBSDNameKey),
                                                        kCFAllocatorDefault, kIORegistryIterateRecursively));
    return to_utf8(name.get());
}

/// Finds the authoring device of a device name. The name is "iokit:<registry entry ID>" from
/// list_cd_drives(), or the BSD name of the disc in the drive: "disk4", "/dev/disk4" or "/dev/rdisk4".
Result<IoObject> find_drive(const std::string& device) {
    if (device.rfind(registry_prefix, 0) == 0) {
        const std::string number = device.substr(std::strlen(registry_prefix));
        char* end = nullptr;
        const unsigned long long id = std::strtoull(number.c_str(), &end, 0);
        if (number.empty() || end == nullptr || *end != '\0') {
            return fail(ErrorCode::invalid_argument, device + " is not a correct IOKit device name");
        }
        IoObject entry(IOServiceGetMatchingService(MACH_PORT_NULL, IORegistryEntryIDMatching(id)));
        if (entry.get() == 0 || !is_authoring_device(entry.get())) {
            return fail(ErrorCode::not_found, device + " is not a CD drive");
        }
        return entry;
    }
    std::string bsd = device;
    for (const char* prefix : {"/dev/r", "/dev/"}) {
        if (bsd.rfind(prefix, 0) == 0) {
            bsd = bsd.substr(std::strlen(prefix));
            break;
        }
    }
    if (bsd.empty()) {
        return fail(ErrorCode::invalid_argument,
                    "Give a drive from list_cd_drives() or a disk name, for example disk4");
    }
    // The BSD name of the disc is in the registry below the drive. Go up until an authoring device.
    IoObject entry(IOServiceGetMatchingService(MACH_PORT_NULL, IOBSDNameMatching(MACH_PORT_NULL, 0, bsd.c_str())));
    while (entry.get() != 0) {
        if (is_authoring_device(entry.get())) {
            return entry;
        }
        io_registry_entry_t parent = 0;
        if (IORegistryEntryGetParentEntry(entry.get(), kIOServicePlane, &parent) != KERN_SUCCESS) {
            parent = 0;
        }
        entry.reset(parent);
    }
    return fail(ErrorCode::not_found, device + " is not a CD drive or a disc in a CD drive");
}

/// The result of a Disk Arbitration request, and a semaphore that the callback signals.
struct DiskRequest {
    dispatch_semaphore_t done{nullptr};  ///< Signalled when the request is complete.
    DAReturn status{kDAReturnSuccess};   ///< The status of the request.
};

/// Receives the result of an unmount or a mount and signals the waiting thread.
void disk_request_done(DADiskRef /*disk*/, DADissenterRef dissenter, void* context) {
    auto* request = static_cast<DiskRequest*>(context);
    request->status = dissenter == nullptr ? kDAReturnSuccess : DADissenterGetStatus(dissenter);
    dispatch_semaphore_signal(request->done);
}

/// Unmounts the disc of a drive, and mounts it again when it is released. The system mounts an audio
/// CD as a volume. A program can get exclusive access to the drive only when no volume of the disc is mounted.
class DiscMount {
public:
    /// Makes a holder that has not unmounted a disc.
    DiscMount() = default;

    /// Mounts the disc again if this holder unmounted it.
    ~DiscMount() { remount(); }

    DiscMount(const DiscMount&) = delete;
    DiscMount& operator=(const DiscMount&) = delete;

    /// Unmounts all volumes of a disc. A disc that has no mounted volume is not an error.
    Result<void> unmount(const std::string& bsd_name) {
        session_ = DASessionCreate(kCFAllocatorDefault);
        if (session_ == nullptr) {
            return fail(ErrorCode::io, "Cannot start a Disk Arbitration session");
        }
        queue_ = dispatch_queue_create("org.deckcast.cd.diskarbitration", DISPATCH_QUEUE_SERIAL);
        DASessionSetDispatchQueue(session_, queue_);
        disk_ = DADiskCreateFromBSDName(kCFAllocatorDefault, session_, bsd_name.c_str());
        if (disk_ == nullptr) {
            return fail(ErrorCode::not_found, "Disk Arbitration does not know " + bsd_name);
        }
        const DAReturn status = run(false);
        if (status == kDAReturnNotMounted) {
            return {};
        }
        if (status != kDAReturnSuccess) {
            return fail(ErrorCode::conflict, "Cannot unmount the disc " + bsd_name +
                                                 ": another program uses it (Disk Arbitration status " +
                                                 std::to_string(status) + ")");
        }
        unmounted_ = true;
        return {};
    }

private:
    /// Sends an unmount or a mount of the whole disc and waits for the result.
    DAReturn run(bool mount) {
        // The request is on the heap: when the wait stops at the time limit, the callback can still come later.
        auto* request = new DiskRequest;
        request->done = dispatch_semaphore_create(0);
        if (mount) {
            DADiskMount(disk_, nullptr, kDADiskMountOptionWhole, disk_request_done, request);
        } else {
            DADiskUnmount(disk_, kDADiskUnmountOptionWhole, disk_request_done, request);
        }
        const auto deadline =
            dispatch_time(DISPATCH_TIME_NOW, disk_arbitration_seconds * static_cast<std::int64_t>(NSEC_PER_SEC));
        if (dispatch_semaphore_wait(request->done, deadline) != 0) {
            // Keep the request (a small leak), because the callback can still use it.
            return kDAReturnBusy;
        }
        const DAReturn status = request->status;
        dispatch_release(request->done);
        delete request;
        return status;
    }

    /// Mounts the disc again if this holder unmounted it, then releases the session.
    void remount() {
        if (unmounted_ && disk_ != nullptr) {
            (void)run(true);
        }
        if (disk_ != nullptr) {
            CFRelease(disk_);
        }
        if (session_ != nullptr) {
            DASessionSetDispatchQueue(session_, nullptr);
            CFRelease(session_);
        }
        if (queue_ != nullptr) {
            dispatch_release(queue_);
        }
    }

    DASessionRef session_{nullptr};
    dispatch_queue_t queue_{nullptr};
    DADiskRef disk_{nullptr};
    bool unmounted_{false};
};

/// Sends SCSI commands through the SCSITask user client of IOKit. It holds exclusive access to the drive
/// while it is open.
class IoKitTransport final : public ScsiTransport {
public:
    /// Takes the plug-in, the MMC interface and the SCSITask device interface of a drive with exclusive
    /// access, and the holder of the unmounted disc.
    IoKitTransport(IOCFPlugInInterface** plugin, MMCDeviceInterface** mmc, SCSITaskDeviceInterface** device,
                   std::unique_ptr<DiscMount> mount) noexcept
        : plugin_(plugin), mmc_(mmc), device_(device), mount_(std::move(mount)) {}

    /// Releases exclusive access and the interfaces. Then the disc is mounted again.
    ~IoKitTransport() override {
        (*device_)->ReleaseExclusiveAccess(device_);
        (*device_)->Release(device_);
        (*mmc_)->Release(mmc_);
        IODestroyPlugInInterface(plugin_);
    }

    IoKitTransport(const IoKitTransport&) = delete;
    IoKitTransport& operator=(const IoKitTransport&) = delete;

    /// Sends a command with a SCSITask and waits for it.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<std::uint8_t> data, DataDirection direction,
                               std::chrono::milliseconds timeout) override {
        if (data.size() > std::numeric_limits<std::uint32_t>::max()) {
            return fail(ErrorCode::invalid_argument, "The SCSI data buffer is too large");
        }
        SCSITaskInterface** task = (*device_)->CreateSCSITask(device_);
        if (task == nullptr) {
            return fail(ErrorCode::io, "Cannot make a SCSI task");
        }
        auto result = run(task, cdb, data, direction, timeout);
        (*task)->Release(task);
        return result;
    }

private:
    /// Sets up one task, runs it and reads its status.
    static Result<ScsiStatus> run(SCSITaskInterface** task, const Cdb& cdb, std::span<std::uint8_t> data,
                                  DataDirection direction, std::chrono::milliseconds timeout) {
        std::array<UInt8, 16> command{};
        std::memcpy(command.data(), cdb.bytes.data(), cdb.size);
        if ((*task)->SetCommandDescriptorBlock(task, command.data(), static_cast<UInt8>(cdb.size)) !=
            kIOReturnSuccess) {
            return fail(ErrorCode::invalid_argument, "IOKit refused the SCSI command block");
        }
        IOVirtualRange range{};
        range.address = static_cast<IOVirtualAddress>(reinterpret_cast<std::uintptr_t>(data.data()));
        range.length = static_cast<IOByteCount>(data.size());
        int transfer = kSCSIDataTransfer_FromInitiatorToTarget;
        if (data.empty() || direction == DataDirection::none) {
            transfer = kSCSIDataTransfer_NoDataTransfer;
        } else if (direction == DataDirection::from_device) {
            transfer = kSCSIDataTransfer_FromTargetToInitiator;
        }
        const auto entries = static_cast<UInt8>(transfer == kSCSIDataTransfer_NoDataTransfer ? 0 : 1);
        if ((*task)->SetScatterGatherEntries(task, entries == 0 ? nullptr : &range, entries,
                                             static_cast<UInt64>(entries == 0 ? 0 : data.size()),
                                             static_cast<UInt8>(transfer)) != kIOReturnSuccess) {
            return fail(ErrorCode::invalid_argument, "IOKit refused the SCSI data buffer");
        }
        const auto milliseconds = timeout.count() < 1 ? 1 : timeout.count();
        const auto limit = static_cast<long long>(std::numeric_limits<UInt32>::max());
        (void)(*task)->SetTimeoutDuration(task, static_cast<UInt32>(milliseconds > limit ? limit : milliseconds));

        SCSI_Sense_Data sense{};
        SCSITaskStatus task_status = kSCSITaskStatus_No_Status;
        UInt64 transferred = 0;
        const IOReturn sent = (*task)->ExecuteTaskSync(task, &sense, &task_status, &transferred);
        SCSIServiceResponse response = kSCSIServiceResponse_Request_In_Process;
        (void)(*task)->GetSCSIServiceResponse(task, &response);
        if (sent != kIOReturnSuccess || response != kSCSIServiceResponse_TASK_COMPLETE) {
            return fail(ErrorCode::io, "The SCSI task did not complete (IOReturn " + std::to_string(sent) +
                                           ", service response " + std::to_string(static_cast<int>(response)) + ")");
        }
        ScsiStatus status;
        status.status = static_cast<int>(task_status);
        status.transferred = static_cast<std::size_t>(transferred);
        if (task_status == kSCSITaskStatus_CHECK_CONDITION) {
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(&sense);
            if (auto parsed = parse_sense(std::span<const std::uint8_t>(bytes, sizeof(sense))); parsed.ok()) {
                status.sense = parsed.value();
            }
        }
        return status;
    }

    IOCFPlugInInterface** plugin_;
    MMCDeviceInterface** mmc_;
    SCSITaskDeviceInterface** device_;
    std::unique_ptr<DiscMount> mount_;
};

}  // namespace

/// Opens the IOKit transport of a drive: unmounts its disc, then gets exclusive access through the MMC user client.
Result<std::unique_ptr<ScsiTransport>> open_scsi_transport(const std::string& device) {
    auto found = find_drive(device);
    if (!found.ok()) {
        return found.error();
    }
    IoObject drive = std::move(found.value());

    auto mount = std::make_unique<DiscMount>();
    if (const std::string bsd = disc_bsd_name(drive.get()); !bsd.empty()) {
        if (auto unmounted = mount->unmount(bsd); !unmounted.ok()) {
            return unmounted.error();
        }
    }

    IOCFPlugInInterface** plugin = nullptr;
    SInt32 score = 0;
    if (IOCreatePlugInInterfaceForService(drive.get(), kIOMMCDeviceUserClientTypeID, kIOCFPlugInInterfaceID, &plugin,
                                          &score) != kIOReturnSuccess ||
        plugin == nullptr) {
        return fail(ErrorCode::io, "Cannot open the MMC user client of " + device);
    }
    MMCDeviceInterface** mmc = nullptr;
    if ((*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOMMCDeviceInterfaceID),
                                  reinterpret_cast<LPVOID*>(&mmc)) != S_OK ||
        mmc == nullptr) {
        IODestroyPlugInInterface(plugin);
        return fail(ErrorCode::io, "The drive " + device + " has no MMC interface");
    }
    SCSITaskDeviceInterface** task_device = (*mmc)->GetSCSITaskDeviceInterface(mmc);
    if (task_device == nullptr) {
        (*mmc)->Release(mmc);
        IODestroyPlugInInterface(plugin);
        return fail(ErrorCode::io, "The drive " + device + " has no SCSITask interface");
    }
    const IOReturn access = (*task_device)->ObtainExclusiveAccess(task_device);
    if (access != kIOReturnSuccess) {
        (*task_device)->Release(task_device);
        (*mmc)->Release(mmc);
        IODestroyPlugInInterface(plugin);
        return fail(ErrorCode::conflict, "Cannot get exclusive access to " + device +
                                             ": another program uses the drive (IOReturn " + std::to_string(access) +
                                             ")");
    }
    return std::unique_ptr<ScsiTransport>(std::make_unique<IoKitTransport>(plugin, mmc, task_device, std::move(mount)));
}

/// Lists the CD drives: the authoring devices in the IOKit registry, as "iokit:<registry entry ID>".
std::vector<std::string> list_cd_drives() {
    std::vector<std::string> drives;
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                             &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef properties = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (match == nullptr || properties == nullptr) {
        if (match != nullptr) {
            CFRelease(match);
        }
        if (properties != nullptr) {
            CFRelease(properties);
        }
        return drives;
    }
    CFDictionarySetValue(properties, CFSTR(kIOPropertySCSITaskDeviceCategory),
                         CFSTR(kIOPropertySCSITaskAuthoringDevice));
    CFDictionarySetValue(match, CFSTR(kIOPropertyMatchKey), properties);
    CFRelease(properties);
    io_iterator_t iterator = 0;
    // IOServiceGetMatchingServices releases the matching dictionary.
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, match, &iterator) != KERN_SUCCESS) {
        return drives;
    }
    const IoObject hold(iterator);
    while (true) {
        const IoObject entry(IOIteratorNext(iterator));
        if (entry.get() == 0) {
            break;
        }
        if (std::string name = device_name(entry.get()); !name.empty()) {
            drives.push_back(std::move(name));
        }
    }
    return drives;
}

}  // namespace dc::cd

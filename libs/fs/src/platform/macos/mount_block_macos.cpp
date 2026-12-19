// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/mount_block.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <dispatch/dispatch.h>

namespace dc::fs {

namespace {

/// Tells if Disk Arbitration calls the disk internal. A disk with no answer (for example a disk image) is not
/// refused.
bool is_external(DADiskRef disk) {
    CFDictionaryRef description = DADiskCopyDescription(disk);
    if (description == nullptr) {
        return false;
    }
    bool external = false;
    const void* internal = CFDictionaryGetValue(description, kDADiskDescriptionDeviceInternalKey);
    if (internal != nullptr && CFGetTypeID(internal) == CFBooleanGetTypeID()) {
        external = !CFBooleanGetValue(static_cast<CFBooleanRef>(internal));
    }
    CFRelease(description);
    return external;
}

/// The Disk Arbitration approval callback: refuses the mount of an external disk, and accepts all other mounts.
DADissenterRef refuse_external_mount(DADiskRef disk, void* /*context*/) {
    if (!is_external(disk)) {
        return nullptr;
    }
    return DADissenterCreate(kCFAllocatorDefault, kDAReturnNotPermitted, CFSTR("DeckCast forensic mode is on"));
}

/// The macOS block: a Disk Arbitration session with the approval callback, on its own dispatch queue.
class DiskArbitrationBlock final : public MountBlock {
public:
    /// Takes the session and the queue, which already have the callback.
    DiskArbitrationBlock(DASessionRef session, dispatch_queue_t queue) noexcept : session_(session), queue_(queue) {}

    /// Stops the block when the caller did not.
    ~DiskArbitrationBlock() override { (void)DiskArbitrationBlock::stop(); }

    DiskArbitrationBlock(const DiskArbitrationBlock&) = delete;
    DiskArbitrationBlock& operator=(const DiskArbitrationBlock&) = delete;
    DiskArbitrationBlock(DiskArbitrationBlock&&) = delete;
    DiskArbitrationBlock& operator=(DiskArbitrationBlock&&) = delete;

    /// Gives MountBlockMethod::disk_arbitration.
    [[nodiscard]] MountBlockMethod method() const noexcept override { return MountBlockMethod::disk_arbitration; }

    /// Gives empty text: the system removes the callback when the process ends.
    [[nodiscard]] std::string restore_data() const override { return {}; }

    /// Removes the callback and releases the session and the queue.
    [[nodiscard]] Result<void> stop() override {
        if (session_ == nullptr) {
            return {};
        }
        DAUnregisterApprovalCallback(session_, reinterpret_cast<void*>(&refuse_external_mount), nullptr);
        DASessionSetDispatchQueue(session_, nullptr);
        CFRelease(session_);
        dispatch_release(queue_);
        session_ = nullptr;
        queue_ = nullptr;
        return {};
    }

private:
    DASessionRef session_;
    dispatch_queue_t queue_;
};

}  // namespace

/// Gives true: macOS has Disk Arbitration.
bool can_block_mounts() noexcept {
    return true;
}

/// Makes a Disk Arbitration session, adds the approval callback for all disks and starts the session on a queue.
Result<std::unique_ptr<MountBlock>> start_mount_block(const MountBlockOptions& /*options*/) {
    DASessionRef session = DASessionCreate(kCFAllocatorDefault);
    if (session == nullptr) {
        return fail(ErrorCode::io, "Cannot make a Disk Arbitration session");
    }
    dispatch_queue_t queue = dispatch_queue_create("org.deckcast.mount-block", DISPATCH_QUEUE_SERIAL);
    DARegisterDiskMountApprovalCallback(session, nullptr, &refuse_external_mount, nullptr);
    DASessionSetDispatchQueue(session, queue);
    return std::unique_ptr<MountBlock>(std::make_unique<DiskArbitrationBlock>(session, queue));
}

/// Does nothing: the system removes the callback of a process that ended.
Result<void> restore_mount_block(std::string_view /*restore_data*/, const MountBlockOptions& /*options*/) {
    return {};
}

}  // namespace dc::fs

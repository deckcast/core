// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// macOS: getmntinfo() gives the mounted volumes. Disk Arbitration gives the label, the UUID, and if
// the disk is removable, ejectable, external or on USB or SD.

#include <deckcast/fs/drives.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/ucred.h>

#include <array>
#include <string>
#include <string_view>

namespace dc::fs {

namespace {

/// Releases a Core Foundation object at the end of the scope.
template <class T>
class CfRef {
public:
    /// Takes an object that the caller owns, or nullptr.
    explicit CfRef(T ref) noexcept : ref_(ref) {}
    /// Releases the object.
    ~CfRef() {
        if (ref_ != nullptr) {
            CFRelease(ref_);
        }
    }
    CfRef(const CfRef&) = delete;
    CfRef& operator=(const CfRef&) = delete;
    /// Gives the object.
    [[nodiscard]] T get() const noexcept { return ref_; }

private:
    T ref_;
};

/// Gives UTF-8 text from a CFString, or empty text.
std::string to_utf8(CFStringRef text) {
    if (text == nullptr) {
        return {};
    }
    const CFIndex length = CFStringGetLength(text);
    const CFIndex size = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    std::string out(static_cast<usize>(size), '\0');
    if (!CFStringGetCString(text, out.data(), size, kCFStringEncodingUTF8)) {
        return {};
    }
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

/// Gives a boolean value of a disk description, or the default when the key is missing.
bool flag(CFDictionaryRef description, CFStringRef key, bool fallback) {
    const auto value = static_cast<CFBooleanRef>(CFDictionaryGetValue(description, key));
    if (value == nullptr || CFGetTypeID(value) != CFBooleanGetTypeID()) {
        return fallback;
    }
    return CFBooleanGetValue(value) != 0;
}

/// Fills the label, the UUID and the removable flag of a drive from Disk Arbitration.
void describe(DASessionRef session, Drive& drive) {
    std::string_view bsd = drive.device;
    if (bsd.starts_with("/dev/")) {
        bsd.remove_prefix(5);
    }
    const std::string name(bsd);
    const CfRef<DADiskRef> disk(DADiskCreateFromBSDName(kCFAllocatorDefault, session, name.c_str()));
    if (disk.get() == nullptr) {
        return;
    }
    const CfRef<CFDictionaryRef> description(DADiskCopyDescription(disk.get()));
    if (description.get() == nullptr) {
        return;
    }
    const auto label =
        static_cast<CFStringRef>(CFDictionaryGetValue(description.get(), kDADiskDescriptionVolumeNameKey));
    if (label != nullptr && CFGetTypeID(label) == CFStringGetTypeID()) {
        drive.label = to_utf8(label);
    }
    const auto uuid = static_cast<CFUUIDRef>(CFDictionaryGetValue(description.get(), kDADiskDescriptionVolumeUUIDKey));
    if (uuid != nullptr && CFGetTypeID(uuid) == CFUUIDGetTypeID()) {
        const CfRef<CFStringRef> text(CFUUIDCreateString(kCFAllocatorDefault, uuid));
        drive.volume_id = to_utf8(text.get());
    }
    const auto protocol =
        static_cast<CFStringRef>(CFDictionaryGetValue(description.get(), kDADiskDescriptionDeviceProtocolKey));
    const std::string bus =
        (protocol != nullptr && CFGetTypeID(protocol) == CFStringGetTypeID()) ? to_utf8(protocol) : std::string();
    drive.removable = flag(description.get(), kDADiskDescriptionMediaRemovableKey, false) ||
                      flag(description.get(), kDADiskDescriptionMediaEjectableKey, false) ||
                      !flag(description.get(), kDADiskDescriptionDeviceInternalKey, true) || bus == "USB" ||
                      bus == "Secure Digital";
}

}  // namespace

/// Gives the volumes that the computer has mounted now.
Result<std::vector<Drive>> list_drives() {
    struct statfs* mounts = nullptr;
    const int count = ::getmntinfo(&mounts, MNT_NOWAIT);
    if (count <= 0 || mounts == nullptr) {
        return fail(ErrorCode::io, "getmntinfo() gave no volumes");
    }
    const CfRef<DASessionRef> session(DASessionCreate(kCFAllocatorDefault));
    std::vector<Drive> drives;
    for (int i = 0; i < count; ++i) {
        const struct statfs& m = mounts[i];
        const std::string_view source = m.f_mntfromname;
        const std::string_view type = m.f_fstypename;
        if (!source.starts_with("/dev/") || (m.f_flags & MNT_LOCAL) == 0 || type == "cd9660" || type == "udf" ||
            type == "cddafs") {
            continue;
        }
        // The system volumes in /System/Volumes have MNT_DONTBROWSE: Finder does not show them.
        if ((m.f_flags & MNT_DONTBROWSE) != 0) {
            continue;
        }
        Drive drive;
        drive.root = m.f_mntonname;
        drive.device = std::string(source);
        drive.file_system = std::string(type);
        drive.read_only = (m.f_flags & MNT_RDONLY) != 0;
        drive.total_bytes = static_cast<u64>(m.f_blocks) * m.f_bsize;
        drive.free_bytes = static_cast<u64>(m.f_bavail) * m.f_bsize;
        if (session.get() != nullptr) {
            describe(session.get(), drive);
        }
        drives.push_back(std::move(drive));
    }
    return drives;
}

}  // namespace dc::fs

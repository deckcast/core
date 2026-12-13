// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Linux: the mount table is /proc/self/mountinfo. The labels and UUIDs are the links in
// /dev/disk/by-label and /dev/disk/by-uuid. sysfs tells if a disk is removable or on USB.

#include <deckcast/fs/drives.hpp>

#include <sys/statvfs.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>

namespace dc::fs {

namespace {

/// Reads a whole text file, or gives empty text.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

/// Decodes the escapes of udev link names ("\x20" is a space).
std::string unescape_udev(const std::string& name) {
    std::string out;
    for (usize i = 0; i < name.size(); ++i) {
        if (name[i] == '\\' && i + 3 < name.size() && name[i + 1] == 'x') {
            const std::string hex = name.substr(i + 2, 2);
            char* end = nullptr;
            const long value = std::strtol(hex.c_str(), &end, 16);
            if (end == hex.c_str() + 2) {
                out.push_back(static_cast<char>(value));
                i += 3;
                continue;
            }
        }
        out.push_back(name[i]);
    }
    return out;
}

/// Gives the names of the links in a folder of /dev/disk, by the canonical device that they point to.
std::map<std::string, std::string> disk_links(const char* folder) {
    std::map<std::string, std::string> links;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const auto target = std::filesystem::canonical(entry.path(), ec);
        if (!ec) {
            links.emplace(target.string(), unescape_udev(entry.path().filename().string()));
        }
    }
    return links;
}

/// Tells if a block device is removable: the removable flag of its disk, a USB bus, or a memory card.
bool is_removable(const std::string& device) {
    std::error_code ec;
    const auto canonical = std::filesystem::canonical(device, ec);
    if (ec) {
        return false;
    }
    const std::string name = canonical.filename().string();
    if (name.starts_with("mmcblk")) {
        return true;
    }
    auto sys = std::filesystem::canonical(std::filesystem::path("/sys/class/block") / name, ec);
    if (ec) {
        return false;
    }
    if (sys.string().find("/usb") != std::string::npos) {
        return true;
    }
    // A partition has no "removable" file: its disk is the parent folder.
    auto flag = sys / "removable";
    if (!std::filesystem::exists(flag, ec)) {
        flag = sys.parent_path() / "removable";
    }
    return read_text(flag).starts_with('1');
}

}  // namespace

/// Gives the volumes that the computer has mounted now.
Result<std::vector<Drive>> list_drives() {
    const std::string text = read_text("/proc/self/mountinfo");
    if (text.empty()) {
        return fail(ErrorCode::io, "Cannot read /proc/self/mountinfo");
    }
    auto drives = parse_mountinfo(text);
    const auto labels = disk_links("/dev/disk/by-label");
    const auto uuids = disk_links("/dev/disk/by-uuid");
    for (auto& drive : drives) {
        std::error_code ec;
        const auto canonical = std::filesystem::canonical(drive.device, ec);
        const std::string key = ec ? drive.device : canonical.string();
        if (const auto it = labels.find(key); it != labels.end()) {
            drive.label = it->second;
        }
        if (const auto it = uuids.find(key); it != uuids.end()) {
            drive.volume_id = it->second;
        }
        drive.removable = is_removable(drive.device);
        struct statvfs info {};
        if (::statvfs(drive.root.c_str(), &info) == 0) {
            drive.total_bytes = static_cast<u64>(info.f_blocks) * info.f_frsize;
            drive.free_bytes = static_cast<u64>(info.f_bavail) * info.f_frsize;
        }
    }
    return drives;
}

}  // namespace dc::fs

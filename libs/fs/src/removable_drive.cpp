// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/removable_drive.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>

namespace dc::fs {

/// Gives the name of a bus.
const char* drive_bus_name(DriveBus bus) noexcept {
    switch (bus) {
        case DriveBus::usb: return "USB";
        case DriveBus::sd: return "Memory card";
        case DriveBus::other: return "Other";
        case DriveBus::unknown: break;
    }
    return "Unknown";
}

namespace {

/// Reads the first line of a small sysfs file without the spaces at its ends. A missing file gives "".
std::string read_line(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    const auto first = line.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = line.find_last_not_of(" \t\r\n");
    return line.substr(first, last - first + 1);
}

/// Decodes the octal escapes of /proc/self/mounts (for example \040 for a space).
std::string unescape_mount(std::string_view text) {
    std::string out;
    for (usize i = 0; i < text.size(); ++i) {
        const auto digit = [](char c) { return c >= '0' && c <= '7'; };
        if (text[i] == '\\' && i + 3 < text.size() && digit(text[i + 1]) && digit(text[i + 2]) && digit(text[i + 3])) {
            out += static_cast<char>((text[i + 1] - '0') * 64 + (text[i + 2] - '0') * 8 + (text[i + 3] - '0'));
            i += 3;
            continue;
        }
        out += text[i];
    }
    return out;
}

/// One line of /proc/self/mounts: the device and the mount point.
struct MountLine {
    std::string device;
    std::string mount_point;
};

/// Reads the device and the mount point of each line of /proc/self/mounts.
std::vector<MountLine> parse_mounts(std::string_view mounts) {
    std::vector<MountLine> lines;
    std::istringstream in{std::string(mounts)};
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string device;
        std::string point;
        if (fields >> device >> point) {
            lines.push_back({unescape_mount(device), unescape_mount(point)});
        }
    }
    return lines;
}

/// Reads the device of each line of /proc/swaps after the header.
std::set<std::string> parse_swaps(std::string_view swaps) {
    std::set<std::string> devices;
    std::istringstream in{std::string(swaps)};
    std::string line;
    std::getline(in, line);  // The header.
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string device;
        if (fields >> device) {
            devices.insert(unescape_mount(device));
        }
    }
    return devices;
}

/// Tells if a name is a kind of block device that is never a removable drive for Dub.
bool skipped_name(const std::string& name) {
    static constexpr const char* kPrefixes[] = {"loop", "ram", "zram", "sr", "dm-", "md", "nbd", "fd", "nvme"};
    return std::any_of(std::begin(kPrefixes), std::end(kPrefixes),
                       [&](const char* prefix) { return name.rfind(prefix, 0) == 0; });
}

}  // namespace

/// Reads each block device of the folder and keeps the removable drives that are not the system drive.
std::vector<RemovableDrive> scan_sysfs_drives(const std::filesystem::path& sys_block, std::string_view mounts,
                                              std::string_view swaps) {
    namespace sfs = std::filesystem;
    std::vector<RemovableDrive> drives;
    std::error_code error;
    const auto mount_lines = parse_mounts(mounts);
    const auto swap_devices = parse_swaps(swaps);
    static constexpr const char* kSystemPoints[] = {"/", "/boot", "/boot/efi", "/usr", "/var", "/home"};
    std::vector<std::string> names;
    for (const auto& entry : sfs::directory_iterator(sys_block, error)) {
        names.push_back(entry.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        if (skipped_name(name)) {
            continue;
        }
        const sfs::path dir = sys_block / name;
        const std::string real = sfs::weakly_canonical(dir, error).generic_string();
        const bool usb = real.find("/usb") != std::string::npos;
        const bool sd = name.rfind("mmcblk", 0) == 0 && read_line(dir / "device" / "type") == "SD";
        const bool removable = read_line(dir / "removable") == "1";
        if (!usb && !sd && !removable) {
            continue;
        }
        RemovableDrive drive;
        drive.device = "/dev/" + name;
        drive.bus = usb ? DriveBus::usb : (sd ? DriveBus::sd : DriveBus::other);
        drive.size = std::strtoull(read_line(dir / "size").c_str(), nullptr, 10) * 512;
        if (drive.size == 0) {
            continue;
        }
        const auto block = std::strtoul(read_line(dir / "queue" / "logical_block_size").c_str(), nullptr, 10);
        drive.sector_size = block >= 512 ? static_cast<u32>(block) : 512;
        const std::string vendor = read_line(dir / "device" / "vendor");
        const std::string model = read_line(dir / "device" / (sd ? "name" : "model"));
        drive.model = vendor.empty() ? model : (model.empty() ? vendor : vendor + " " + model);
        // The devices of the drive: the whole drive and each partition (a folder with a "partition" file).
        std::set<std::string> devices{drive.device};
        for (const auto& entry : sfs::directory_iterator(dir, error)) {
            if (entry.is_directory(error) && sfs::exists(entry.path() / "partition", error)) {
                devices.insert("/dev/" + entry.path().filename().string());
            }
        }
        bool system = false;
        for (const auto& line : mount_lines) {
            if (devices.count(line.device) != 0) {
                drive.volumes.push_back(line.mount_point);
                system = system || std::any_of(std::begin(kSystemPoints), std::end(kSystemPoints),
                                               [&](const char* p) { return line.mount_point == p; });
            }
        }
        for (const auto& device : devices) {
            system = system || swap_devices.count(device) != 0;
        }
        if (!system) {
            drives.push_back(std::move(drive));
        }
    }
    return drives;
}

/// Checks the range against the sector size and the size.
Result<void> check_raw_range(u64 offset, u64 length, u32 sector_size, u64 size) {
    if (sector_size == 0 || offset % sector_size != 0 || length % sector_size != 0) {
        return fail(ErrorCode::invalid_argument,
                    "The offset and the length must be whole sectors of " + std::to_string(sector_size) + " bytes");
    }
    if (offset > size || length > size - offset) {
        return fail(ErrorCode::invalid_argument, "The range is after the end of the drive");
    }
    return {};
}

/// Keeps the drive and its geometry.
RawDriveSource::RawDriveSource(std::unique_ptr<RawDrive> drive)
    : drive_(std::move(drive)), block_(drive_->sector_size()), count_(drive_->size() / drive_->sector_size()) {}

/// Finds the chunk in the cache, else reads it into the chunk that was used last a long time ago.
Result<const RawDriveSource::Chunk*> RawDriveSource::chunk(u64 index) {
    Chunk* oldest = &chunks_[0];
    for (auto& c : chunks_) {
        if (c.index == index) {
            c.used = ++clock_;
            return &c;
        }
        if (c.used < oldest->used) {
            oldest = &c;
        }
    }
    const u64 offset = index * chunk_bytes;
    const u64 size = count_ * block_;
    const auto bytes = static_cast<u32>(std::min<u64>(chunk_bytes, size - offset));
    oldest->data.resize(chunk_bytes);
    oldest->index = ~u64{0};
    ++drive_reads_;
    if (auto read = drive_->read(offset, std::span<u8>(oldest->data.data(), bytes)); !read.ok()) {
        return read.error();
    }
    oldest->index = index;
    oldest->bytes = bytes;
    oldest->used = ++clock_;
    return oldest;
}

/// Reads large ranges from the drive, and small ranges from the chunks of the cache.
Result<void> RawDriveSource::read(u64 first, u32 count, std::span<u8> out) {
    const u64 bytes = u64{count} * block_;
    if (first > count_ || count > count_ - first) {
        return fail(ErrorCode::invalid_argument, "The read is after the end of the drive");
    }
    if (out.size() < bytes) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    u64 offset = first * block_;
    if (bytes >= chunk_bytes) {
        ++drive_reads_;
        return drive_->read(offset, out.first(static_cast<usize>(bytes)));
    }
    for (u64 done = 0; done < bytes;) {
        auto c = chunk(offset / chunk_bytes);
        if (!c.ok()) {
            return c.error();
        }
        const u64 inside = offset % chunk_bytes;
        const u64 part = std::min<u64>(bytes - done, c.value()->bytes - inside);
        std::copy_n(c.value()->data.begin() + static_cast<std::ptrdiff_t>(inside), part,
                    out.begin() + static_cast<std::ptrdiff_t>(done));
        done += part;
        offset += part;
    }
    return {};
}

/// Makes a drive in memory.
MemoryDrive::MemoryDrive(u64 size, u32 sector_size, u8 fill)
    : bytes_(static_cast<usize>(sector_size == 0 ? 0 : size / sector_size * sector_size), fill),
      sector_size_(sector_size) {}

/// Copies the data into the drive.
Result<void> MemoryDrive::write(u64 offset, std::span<const u8> data) {
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, bytes_.size()); !checked.ok()) {
        return checked;
    }
    std::copy(data.begin(), data.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(offset));
    return {};
}

/// Copies the data out of the drive.
Result<void> MemoryDrive::read(u64 offset, std::span<u8> data) {
    if (auto checked = check_raw_range(offset, data.size(), sector_size_, bytes_.size()); !checked.ok()) {
        return checked;
    }
    for (const u64 bad : bad_reads_) {
        if (bad * sector_size_ >= offset && bad * sector_size_ < offset + data.size()) {
            return fail(ErrorCode::io, "Sector " + std::to_string(bad) + " cannot be read");
        }
    }
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), data.size(), data.begin());
    return {};
}

/// Counts the flushes.
Result<void> MemoryDrive::flush() {
    ++flushes_;
    return {};
}

}  // namespace dc::fs

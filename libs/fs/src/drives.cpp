// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/drives.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::fs {

namespace {

/// Tells if a character is a path separator.
constexpr bool is_separator(char c) noexcept {
    return c == '/' || c == '\\';
}

/// Gives an ASCII letter in lower case.
constexpr char fold(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Removes the separators at the end of a path, but keeps a root such as "/" or "E:\".
std::string_view trim_end(std::string_view path) noexcept {
    while (path.size() > 1 && is_separator(path.back())) {
        if (path.size() == 3 && path[1] == ':') {
            break;
        }
        path.remove_suffix(1);
    }
    return path;
}

/// Splits text into the fields that spaces separate.
std::vector<std::string_view> split_fields(std::string_view line) {
    std::vector<std::string_view> fields;
    usize start = 0;
    while (start < line.size()) {
        while (start < line.size() && line[start] == ' ') {
            ++start;
        }
        usize end = start;
        while (end < line.size() && line[end] != ' ') {
            ++end;
        }
        if (end > start) {
            fields.push_back(line.substr(start, end - start));
        }
        start = end;
    }
    return fields;
}

/// Decodes the octal escapes of mountinfo ("\040" is a space, "\134" is a backslash).
std::string unescape_mount(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3 < text.size()) {
            const char a = text[i + 1];
            const char b = text[i + 2];
            const char c = text[i + 3];
            if (a >= '0' && a <= '3' && b >= '0' && b <= '7' && c >= '0' && c <= '7') {
                out.push_back(static_cast<char>(((a - '0') << 6) | ((b - '0') << 3) | (c - '0')));
                i += 3;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

/// Tells if a comma list of mount options has an option.
bool has_option(std::string_view options, std::string_view option) noexcept {
    usize start = 0;
    while (start <= options.size()) {
        const usize end = std::min(options.find(',', start), options.size());
        if (options.substr(start, end - start) == option) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

/// Tells if a mount of a block device is not a drive that a person uses for files.
bool skip_mount(std::string_view source, std::string_view type) noexcept {
    constexpr std::array<std::string_view, 4> devices{"/dev/loop", "/dev/ram", "/dev/zram", "/dev/sr"};
    for (const auto prefix : devices) {
        if (source.starts_with(prefix)) {
            return true;
        }
    }
    constexpr std::array<std::string_view, 5> types{"squashfs", "iso9660", "udf", "erofs", "swap"};
    return std::find(types.begin(), types.end(), type) != types.end();
}

}  // namespace

/// Tells if a path is the root folder or is below it.
bool path_is_within(std::string_view path, std::string_view root, bool fold_case) noexcept {
    path = trim_end(path);
    root = trim_end(root);
    if (root.empty() || path.size() < root.size()) {
        return false;
    }
    for (usize i = 0; i < root.size(); ++i) {
        const char p = path[i];
        const char r = root[i];
        if (is_separator(p) && is_separator(r)) {
            continue;
        }
        if (fold_case ? fold(p) != fold(r) : p != r) {
            return false;
        }
    }
    if (path.size() == root.size()) {
        return true;
    }
    // "/media/dj/STICK2" is not in "/media/dj/STICK". A root that ends with a separator ("/" or "E:\")
    // holds all paths that start with it.
    return is_separator(root.back()) || is_separator(path[root.size()]);
}

/// Tells if two Drive values are the same volume at the same place.
bool same_drive(const Drive& a, const Drive& b) noexcept {
    return a.root == b.root && a.device == b.device && a.volume_id == b.volume_id;
}

/// Compares two lists of drives.
DriveChanges diff_drives(std::span<const Drive> before, std::span<const Drive> after) {
    DriveChanges changes;
    for (const auto& old : before) {
        const bool kept =
            std::any_of(after.begin(), after.end(), [&](const Drive& now) { return same_drive(old, now); });
        if (!kept) {
            changes.removed.push_back(old);
        }
    }
    for (const auto& now : after) {
        const bool known =
            std::any_of(before.begin(), before.end(), [&](const Drive& old) { return same_drive(old, now); });
        if (!known) {
            changes.added.push_back(now);
        }
    }
    return changes;
}

/// Gives the drive that holds a path: the drive with the longest root that the path is in.
std::optional<Drive> drive_of(std::span<const Drive> drives, std::string_view path_utf8) {
    const Drive* best = nullptr;
    for (const auto& drive : drives) {
        const bool windows_root = drive.root.size() >= 2 && drive.root[1] == ':';
        if (path_is_within(path_utf8, drive.root, windows_root) &&
            (best == nullptr || drive.root.size() > best->root.size())) {
            best = &drive;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    return *best;
}

/// Reads the text of /proc/self/mountinfo.
std::vector<Drive> parse_mountinfo(std::string_view text) {
    std::vector<Drive> drives;
    usize start = 0;
    while (start < text.size()) {
        usize end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const auto fields = split_fields(text.substr(start, end - start));
        start = end + 1;
        // id parent major:minor root mount-point options [optional fields] - type source super-options
        const auto dash = std::find(fields.begin(), fields.end(), std::string_view("-"));
        if (fields.size() < 6 || dash == fields.end() || std::distance(dash, fields.end()) < 3 ||
            std::distance(fields.begin(), dash) < 6) {
            continue;
        }
        const std::string_view type = *(dash + 1);
        const std::string source = unescape_mount(*(dash + 2));
        if (!source.starts_with("/dev/") || skip_mount(source, type)) {
            continue;
        }
        if (fields[3] != "/") {
            continue;  // A bind mount of a folder of a volume that is also mounted at its root.
        }
        Drive drive;
        drive.root = unescape_mount(fields[4]);
        drive.device = source;
        drive.file_system = std::string(type);
        drive.read_only = has_option(fields[5], "ro");
        // A device that the system mounts again at a second place is one drive: keep the first place.
        const bool seen =
            std::any_of(drives.begin(), drives.end(), [&](const Drive& d) { return d.device == drive.device; });
        if (!seen) {
            drives.push_back(std::move(drive));
        }
    }
    return drives;
}

/// Makes a watcher that is not started.
DriveWatcher::DriveWatcher(Callback callback, Options options)
    : callback_(std::move(callback)), options_(std::move(options)) {
    if (!options_.lister) {
        options_.lister = [] { return list_drives(); };
    }
    if (options_.interval < std::chrono::milliseconds(10)) {
        options_.interval = std::chrono::milliseconds(10);
    }
}

/// Makes a watcher with the default options.
DriveWatcher::DriveWatcher(Callback callback) : DriveWatcher(std::move(callback), Options{}) {}

/// Stops the thread.
DriveWatcher::~DriveWatcher() {
    stop();
}

/// Reads the drives and keeps only the drives that the options permit.
Result<std::vector<Drive>> DriveWatcher::read_drives() {
    auto listed = options_.lister();
    if (!listed) {
        return listed.error();
    }
    auto drives = std::move(listed).value();
    if (options_.removable_only) {
        std::erase_if(drives, [](const Drive& d) { return !d.removable; });
    }
    return drives;
}

/// Reads the drives and starts the thread.
Result<void> DriveWatcher::start() {
    if (thread_.joinable()) {
        return fail(ErrorCode::conflict, "The drive watcher is already started");
    }
    auto first = read_drives();
    if (!first) {
        return first.error();
    }
    {
        std::lock_guard lock(mutex_);
        stop_ = false;
        drives_ = first.value();
        pending_ = std::move(first).value();
        error_.reset();
    }
    thread_ = std::thread([this] { run(); });
    return {};
}

/// Stops the thread and waits for it.
void DriveWatcher::stop() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

/// Asks the thread to read the mount table now.
void DriveWatcher::poll_now() {
    {
        std::lock_guard lock(mutex_);
        poll_ = true;
    }
    wake_.notify_all();
}

/// Gives the drives of the last read.
std::vector<Drive> DriveWatcher::drives() const {
    std::lock_guard lock(mutex_);
    return drives_;
}

/// Gives the last error of the lister.
std::optional<Error> DriveWatcher::last_error() const {
    std::lock_guard lock(mutex_);
    return error_;
}

/// The body of the thread: gives the first drives, then reads the mount table at each interval.
void DriveWatcher::run() {
    std::vector<Drive> first;
    {
        std::lock_guard lock(mutex_);
        first = std::move(pending_);
        pending_.clear();
    }
    if (!first.empty() && callback_) {
        DriveChanges changes;
        changes.added = std::move(first);
        callback_(changes);
    }
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, options_.interval, [this] { return stop_ || poll_; });
            if (stop_) {
                return;
            }
            poll_ = false;
        }
        auto now = read_drives();
        DriveChanges changes;
        {
            std::lock_guard lock(mutex_);
            if (!now) {
                error_ = now.error();
                continue;
            }
            error_.reset();
            changes = diff_drives(drives_, now.value());
            drives_ = std::move(now).value();
        }
        if (!changes.empty() && callback_) {
            callback_(changes);
        }
    }
}

}  // namespace dc::fs

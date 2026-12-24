// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/host_tree.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <system_error>

namespace dc::fs_jobs {
namespace {

/// Gives the seconds of a calendar time, as if it were UTC, to find the offset of the local time zone.
s64 seconds_of(const std::tm& t) noexcept {
    const s64 days = static_cast<s64>(t.tm_year) * 365 + t.tm_yday + (t.tm_year + 1899) / 4;
    return ((days * 24 + t.tm_hour) * 60 + t.tm_min) * 60 + t.tm_sec;
}

}  // namespace

/// Converts the file time to the system clock, then to the local calendar time and its offset from UTC.
fs::DateTime file_date(const std::filesystem::path& path) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return {};
    }
#if defined(_MSC_VER)
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    // libc++ on macOS has no clock_cast; the file clock gives the conversion.
    const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        std::filesystem::file_time_type::clock::to_sys(time));
#endif
    const std::time_t t = std::chrono::system_clock::to_time_t(system);
    std::tm local{};
    std::tm utc{};
#ifdef _WIN32
    if (localtime_s(&local, &t) != 0 || gmtime_s(&utc, &t) != 0) {
        return {};
    }
#else
    if (localtime_r(&t, &local) == nullptr || gmtime_r(&t, &utc) == nullptr) {
        return {};
    }
#endif
    fs::DateTime d;
    d.year = local.tm_year + 1900;
    d.month = local.tm_mon + 1;
    d.day = local.tm_mday;
    d.hour = local.tm_hour;
    d.minute = local.tm_min;
    d.second = local.tm_sec;
    d.utc_offset_min = static_cast<int>((seconds_of(local) - seconds_of(utc)) / 60);
    return d;
}

/// Sets the time of a file from a local calendar date. A date that is not set changes nothing.
void set_file_date(const std::filesystem::path& path, const fs::DateTime& d) {
    if (!d.valid()) {
        return;
    }
    std::tm local{};
    local.tm_year = d.year - 1900;
    local.tm_mon = d.month - 1;
    local.tm_mday = d.day;
    local.tm_hour = d.hour;
    local.tm_min = d.minute;
    local.tm_sec = d.second;
    local.tm_isdst = -1;
    const std::time_t t = std::mktime(&local);
    if (t == static_cast<std::time_t>(-1)) {
        return;
    }
    const auto system = std::chrono::system_clock::from_time_t(t);
#if defined(_MSC_VER)
    const auto time = std::chrono::clock_cast<std::filesystem::file_time_type::clock>(system);
#else
    const auto time = std::chrono::time_point_cast<std::filesystem::file_time_type::duration>(
        std::filesystem::file_time_type::clock::from_sys(system));
#endif
    std::error_code ec;
    std::filesystem::last_write_time(path, time, ec);
}

/// Copies the folder, removes the '/' characters at its end, and adds one '/' and the name.
std::string join_image_path(std::string_view folder, std::string_view name) {
    while (!folder.empty() && folder.back() == '/') {
        folder.remove_suffix(1);
    }
    std::string out;
    out.reserve(folder.size() + 1 + name.size());
    out += folder;
    out += '/';
    out += name;
    return out;
}

/// Reads all the entries, then sorts them, so that the order does not depend on the file system.
Result<std::vector<std::filesystem::path>> sorted_entries(const std::filesystem::path& folder) {
    std::error_code ec;
    std::vector<std::filesystem::path> children;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        children.push_back(it->path());
    }
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the folder " + path_to_utf8(folder));
    }
    std::sort(children.begin(), children.end());
    return children;
}

}  // namespace dc::fs_jobs

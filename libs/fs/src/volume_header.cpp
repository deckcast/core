// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/volume_header.hpp>

#include <ctime>
#include <utility>

namespace dc::fs {

namespace {

/// Gives the number of days from 1970-01-01 to a date of the proleptic Gregorian calendar.
s64 days_from_civil(s64 y, s64 m, s64 d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const s64 era = (y >= 0 ? y : y - 399) / 400;
    const s64 yoe = y - era * 400;
    const s64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/// Gives the seconds from 1970-01-01 00:00 to the fields of a calendar time, without a time zone.
s64 seconds_of(const std::tm& t) noexcept {
    return days_from_civil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 +
           t.tm_sec;
}

}  // namespace

/// Fills the program into the preparer and the application, and now into three dates.
VolumeHeader default_header(std::string_view program, std::string_view label, const DateTime& now) {
    VolumeHeader h;
    h.label = std::string(label);
    h.preparer = std::string(program);
    h.application = std::string(program);
    h.created = now;
    h.modified = now;
    h.effective = now;
    return h;
}

/// Keeps the existing header and sets the modification date.
VolumeHeader updated_header(VolumeHeader existing, const DateTime& now) {
    existing.modified = now;
    return existing;
}

/// Copies the identifiers and the dates of the reader.
VolumeHeader header_of(const VolumeInfo& info) {
    VolumeHeader h;
    h.label = info.label;
    h.system = info.system;
    h.volume_set = info.volume_set;
    h.publisher = info.publisher;
    h.preparer = info.preparer;
    h.application = info.application;
    h.copyright_file = info.copyright_file;
    h.abstract_file = info.abstract_file;
    h.bibliographic_file = info.bibliographic_file;
    h.created = info.created;
    h.modified = info.modified;
    h.expires = info.expires;
    h.effective = info.effective;
    return h;
}

/// Reads the clock, and takes the offset from the difference of the local and the UTC calendar times.
DateTime now_local() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
    std::tm utc{};
#ifdef _WIN32
    localtime_s(&local, &t);
    gmtime_s(&utc, &t);
#else
    localtime_r(&t, &local);
    gmtime_r(&t, &utc);
#endif
    DateTime d;
    d.year = local.tm_year + 1900;
    d.month = local.tm_mon + 1;
    d.day = local.tm_mday;
    d.hour = local.tm_hour;
    d.minute = local.tm_min;
    d.second = local.tm_sec;
    d.utc_offset_min = static_cast<int>((seconds_of(local) - seconds_of(utc)) / 60);
    return d;
}

}  // namespace dc::fs

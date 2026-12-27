// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "system_zone.hpp"

#include <CoreFoundation/CoreFoundation.h>

#include <array>
#include <map>
#include <mutex>
#include <string>

namespace dc::detail {

const bool system_has_zones = true;

/// Keeps each zone that it finds, so that the zone exists until the program ends.
const void* find_system_zone(std::string_view name) {
    static std::mutex mutex;
    static std::map<std::string, CFTimeZoneRef, std::less<>> zones;
    const std::lock_guard lock(mutex);
    if (const auto found = zones.find(name); found != zones.end()) {
        return found->second;
    }
    CFStringRef text = CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(name.data()),
                                               static_cast<CFIndex>(name.size()), kCFStringEncodingUTF8, false);
    if (text == nullptr) {
        return nullptr;
    }
    // false: do not accept abbreviations such as "EST".
    CFTimeZoneRef zone = CFTimeZoneCreateWithName(kCFAllocatorDefault, text, false);
    CFRelease(text);
    if (zone != nullptr) {
        zones.emplace(std::string(name), zone);
    }
    return zone;
}

/// Core Foundation counts the seconds since 2001.
s64 system_zone_offset_s(const void* zone, s64 utc_s) {
    const auto at = static_cast<CFAbsoluteTime>(utc_s) - kCFAbsoluteTimeIntervalSince1970;
    return static_cast<s64>(CFTimeZoneGetSecondsFromGMT(static_cast<CFTimeZoneRef>(zone), at));
}

/// The longest IANA name has 32 bytes.
std::string local_zone_name() {
    CFTimeZoneRef zone = CFTimeZoneCopySystem();
    if (zone == nullptr) {
        return {};
    }
    std::array<char, 128> name{};
    const bool copied = CFStringGetCString(CFTimeZoneGetName(zone), name.data(), static_cast<CFIndex>(name.size()),
                                           kCFStringEncodingUTF8);
    CFRelease(zone);
    return copied ? std::string(name.data()) : std::string();
}

}  // namespace dc::detail

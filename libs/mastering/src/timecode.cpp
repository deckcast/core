// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/mastering/timecode.hpp>

#include <array>
#include <charconv>
#include <cstdio>
#include <string>
#include <vector>

namespace dc::mastering {

namespace {

/// The identifiers and the names of the formats, in the order of TimeFormat.
struct FormatText {
    TimeFormat format;      ///< The format.
    std::string_view id;    ///< The identifier for files.
    std::string_view name;  ///< The name for people.
};

/// The text of each format.
constexpr std::array<FormatText, 9> format_texts{{
    {TimeFormat::cd_time, "cd-time", "Audio CD time"},
    {TimeFormat::smpte_24, "smpte-24", "SMPTE film (24 fps)"},
    {TimeFormat::smpte_25, "smpte-25", "SMPTE EBU (25 fps)"},
    {TimeFormat::smpte_2997_nd, "smpte-2997-nd", "SMPTE 29.97 (non-drop)"},
    {TimeFormat::smpte_2997_df, "smpte-2997-df", "SMPTE 29.97 (drop frame)"},
    {TimeFormat::smpte_30, "smpte-30", "SMPTE 30 fps"},
    {TimeFormat::samples, "samples", "Samples"},
    {TimeFormat::seconds, "seconds", "Seconds"},
    {TimeFormat::time, "time", "Time"},
}};

/// The frame rate of a SMPTE format as a fraction.
struct Rate {
    s64 num;      ///< The numerator.
    s64 den;      ///< The denominator.
    s64 nominal;  ///< The frames in one counted second: 24, 25 or 30.
};

/// Gives the frame rate of a SMPTE format.
Rate smpte_rate(TimeFormat format) noexcept {
    switch (format) {
        case TimeFormat::smpte_24: return {24, 1, 24};
        case TimeFormat::smpte_25: return {25, 1, 25};
        case TimeFormat::smpte_2997_nd:
        case TimeFormat::smpte_2997_df: return {30000, 1001, 30};
        default: return {30, 1, 30};
    }
}

/// Tells if a format is SMPTE time code.
bool is_smpte(TimeFormat format) noexcept {
    return format == TimeFormat::smpte_24 || format == TimeFormat::smpte_25 || format == TimeFormat::smpte_2997_nd ||
           format == TimeFormat::smpte_2997_df || format == TimeFormat::smpte_30;
}

/// Divides and rounds toward minus infinity.
s64 floor_div(s64 a, s64 b) noexcept {
    s64 q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        --q;
    }
    return q;
}

/// Divides and rounds toward plus infinity.
s64 ceil_div(s64 a, s64 b) noexcept {
    return -floor_div(-a, b);
}

/// Gives the SMPTE frame that has a non-negative sample position.
s64 smpte_frame(s64 samples, const Rate& r) noexcept {
    return floor_div(samples * r.num, samples_per_second * r.den);
}

/// Gives the first sample position of a SMPTE frame.
s64 smpte_frame_start(s64 frame, const Rate& r) noexcept {
    return ceil_div(frame * samples_per_second * r.den, r.num);
}

/// Gives the frame number that a drop-frame display shows for a real frame count: two numbers are
/// skipped at the start of each minute, except each tenth minute.
s64 drop_frame_display(s64 frame) noexcept {
    constexpr s64 per_ten_minutes = 17982;  // 10 × 60 × 30 − 9 × 2
    constexpr s64 per_minute = 1798;        // 60 × 30 − 2
    const s64 d = frame / per_ten_minutes;
    const s64 m = frame % per_ten_minutes;
    const s64 skip = m < 2 ? 18 * d : 18 * d + 2 * ((m - 2) / per_minute);
    return frame + skip;
}

/// Parses an unsigned decimal number. It fails for empty text or other characters.
std::optional<s64> parse_uint(std::string_view text) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }
    s64 value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < 0) {
        return std::nullopt;
    }
    return value;
}

/// Splits a text at each ':' and ';'.
std::vector<std::string_view> split_fields(std::string_view text) {
    std::vector<std::string_view> out;
    usize begin = 0;
    for (usize i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == ':' || text[i] == ';') {
            out.push_back(text.substr(begin, i - begin));
            begin = i + 1;
        }
    }
    return out;
}

/// Parses the fields of a text as integers. Any bad field gives none.
std::optional<std::vector<s64>> parse_fields(std::string_view text) {
    std::vector<s64> values;
    for (const auto field : split_fields(text)) {
        const auto v = parse_uint(field);
        if (!v) {
            return std::nullopt;
        }
        values.push_back(*v);
    }
    return values;
}

/// Parses a decimal number with an optional fraction ("12.345") to thousandths.
std::optional<s64> parse_millis(std::string_view text) {
    const auto dot = text.find('.');
    const auto whole = parse_uint(text.substr(0, dot));
    if (!whole) {
        return std::nullopt;
    }
    s64 millis = 0;
    if (dot != std::string_view::npos) {
        auto frac = text.substr(dot + 1);
        if (frac.empty() || frac.size() > 9) {
            return std::nullopt;
        }
        const auto f = parse_uint(frac);
        if (!f) {
            return std::nullopt;
        }
        s64 scale = 1;
        for (usize i = 0; i < frac.size(); ++i) {
            scale *= 10;
        }
        millis = (*f * 1000 + scale / 2) / scale;
    }
    return *whole * 1000 + millis;
}

/// Formats a non-negative position (without the sign).
std::string format_positive(s64 samples, TimeFormat format, bool cd_hours) {
    char buf[64];
    switch (format) {
        case TimeFormat::cd_time: {
            const s64 sectors = samples / samples_per_sector;
            const s64 ff = sectors % sectors_per_second;
            const s64 total_s = sectors / sectors_per_second;
            if (cd_hours && total_s >= 3600) {
                std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld:%02lld", static_cast<long long>(total_s / 3600),
                              static_cast<long long>(total_s / 60 % 60), static_cast<long long>(total_s % 60),
                              static_cast<long long>(ff));
            } else {
                std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld", static_cast<long long>(total_s / 60),
                              static_cast<long long>(total_s % 60), static_cast<long long>(ff));
            }
            return buf;
        }
        case TimeFormat::samples: return std::to_string(samples);
        case TimeFormat::seconds: {
            const s64 millis = samples * 1000 / samples_per_second;
            std::snprintf(buf, sizeof buf, "%lld.%03lld", static_cast<long long>(millis / 1000),
                          static_cast<long long>(millis % 1000));
            return buf;
        }
        case TimeFormat::time: {
            const s64 millis = samples * 1000 / samples_per_second;
            const s64 s = millis / 1000;
            std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld.%03lld", static_cast<long long>(s / 3600),
                          static_cast<long long>(s / 60 % 60), static_cast<long long>(s % 60),
                          static_cast<long long>(millis % 1000));
            return buf;
        }
        default: break;
    }
    const Rate r = smpte_rate(format);
    s64 frame = smpte_frame(samples, r);
    char sep = ':';
    if (format == TimeFormat::smpte_2997_df) {
        frame = drop_frame_display(frame);
        sep = ';';
    }
    const s64 ff = frame % r.nominal;
    const s64 s = frame / r.nominal;
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld%c%02lld", static_cast<long long>(s / 3600),
                  static_cast<long long>(s / 60 % 60), static_cast<long long>(s % 60), sep, static_cast<long long>(ff));
    return buf;
}

/// Parses SMPTE fields (mm:ss:ff or hh:mm:ss:ff) to a sample position.
std::optional<s64> parse_smpte(const std::vector<s64>& f, TimeFormat format) {
    if (f.size() != 3 && f.size() != 4) {
        return std::nullopt;
    }
    const s64 hh = f.size() == 4 ? f[0] : 0;
    const s64 mm = f[f.size() - 3];
    const s64 ss = f[f.size() - 2];
    const s64 ff = f[f.size() - 1];
    const Rate r = smpte_rate(format);
    if (ss >= 60 || ff >= r.nominal || (f.size() == 4 && mm >= 60)) {
        return std::nullopt;
    }
    const s64 minutes = hh * 60 + mm;
    s64 frame = ((minutes * 60) + ss) * r.nominal + ff;
    if (format == TimeFormat::smpte_2997_df) {
        if (ss == 0 && ff < 2 && minutes % 10 != 0) {
            return std::nullopt;  // these frame numbers do not exist in drop-frame time code
        }
        frame -= 2 * (minutes - minutes / 10);
    }
    return smpte_frame_start(frame, r);
}

}  // namespace

/// Looks up the name of a format in the format table.
std::string_view time_format_name(TimeFormat format) noexcept {
    for (const auto& t : format_texts) {
        if (t.format == format) {
            return t.name;
        }
    }
    return {};
}

/// Looks up the identifier of a format in the format table.
std::string_view time_format_id(TimeFormat format) noexcept {
    for (const auto& t : format_texts) {
        if (t.format == format) {
            return t.id;
        }
    }
    return {};
}

/// Finds the format that has an identifier.
std::optional<TimeFormat> time_format_from_id(std::string_view id) noexcept {
    for (const auto& t : format_texts) {
        if (t.id == id) {
            return t.format;
        }
    }
    return std::nullopt;
}

/// Rounds a sample position down to a sector.
s64 sector_floor(s64 samples) noexcept {
    return floor_div(samples, samples_per_sector);
}

/// Rounds a sample position up to a sector.
s64 sector_ceil(s64 samples) noexcept {
    return ceil_div(samples, samples_per_sector);
}

/// Rounds a sample position to the nearest sector.
s64 sector_nearest(s64 samples) noexcept {
    return floor_div(samples + samples_per_sector / 2, samples_per_sector);
}

/// Formats the magnitude of the position and adds the sign.
std::string format_time(s64 samples, TimeFormat format, bool cd_hours) {
    if (samples < 0) {
        return "-" + format_positive(-samples, format, cd_hours);
    }
    return format_positive(samples, format, cd_hours);
}

/// Removes the sign, parses the fields of the format and applies the sign.
std::optional<s64> parse_time(std::string_view text, TimeFormat format) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    bool negative = false;
    if (!text.empty() && text.front() == '-') {
        negative = true;
        text.remove_prefix(1);
    }
    std::optional<s64> result;
    if (format == TimeFormat::samples) {
        result = parse_uint(text);
    } else if (format == TimeFormat::seconds) {
        if (const auto ms = parse_millis(text)) {
            result = ceil_div(*ms * samples_per_second, 1000);
        }
    } else if (format == TimeFormat::time) {
        const auto colon = text.rfind(':');
        const auto head = colon == std::string_view::npos ? std::string_view{} : text.substr(0, colon);
        const auto tail = colon == std::string_view::npos ? text : text.substr(colon + 1);
        const auto ms = parse_millis(tail);
        const bool has_head = colon != std::string_view::npos;
        const std::optional<std::vector<s64>> f = has_head ? parse_fields(head) : std::vector<s64>{};
        if (!ms || !f || f->size() > 2 || (has_head && *ms >= 60000)) {
            return std::nullopt;
        }
        s64 minutes = 0;
        if (f->size() == 1) {
            minutes = (*f)[0];
        } else if (f->size() == 2) {
            if ((*f)[1] >= 60) {
                return std::nullopt;
            }
            minutes = (*f)[0] * 60 + (*f)[1];
        }
        result = ceil_div((minutes * 60000 + *ms) * samples_per_second, 1000);
    } else if (format == TimeFormat::cd_time) {
        const auto f = parse_fields(text);
        if (f && f->size() >= 2 && f->size() <= 4) {
            const auto& v = *f;
            s64 hh = 0;
            s64 mm = 0;
            s64 ss = 0;
            s64 ff = 0;
            if (v.size() == 2) {
                mm = v[0];
                ss = v[1];
            } else if (v.size() == 3) {
                mm = v[0];
                ss = v[1];
                ff = v[2];
            } else {
                hh = v[0];
                mm = v[1];
                ss = v[2];
                ff = v[3];
                if (mm >= 60) {
                    return std::nullopt;
                }
            }
            if (ss < 60 && ff < sectors_per_second) {
                result = (((hh * 60 + mm) * 60 + ss) * sectors_per_second + ff) * samples_per_sector;
            }
        }
    } else if (is_smpte(format)) {
        if (const auto f = parse_fields(text)) {
            result = parse_smpte(*f, format);
        }
    }
    if (result && negative) {
        *result = -*result;
    }
    return result;
}

}  // namespace dc::mastering

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ewf_internal.hpp"

#include <deckcast/base/hash.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <ctime>
#include <random>

#if DC_FS_HAVE_ZLIB
#include <zlib.h>
#endif

namespace dc::fs::ewf {

/// Calculates the Adler-32 checksum with the checksum class of dc_base.
u32 adler32(std::span<const u8> bytes) noexcept {
    Adler32 a;
    a.update(bytes);
    return a.value();
}

/// Appends one code point to UTF-8 text.
static void append_utf8(std::string& out, u32 cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

/// Decodes UTF-16 code units; a pair of surrogates gives one code point, an unpaired surrogate gives U+FFFD.
std::string utf16_to_utf8(std::span<const u8> bytes, bool little) {
    std::string out;
    out.reserve(bytes.size() / 2);
    const auto unit = [&](usize i) -> u32 {
        return little ? u32{bytes[i]} | (u32{bytes[i + 1]} << 8U) : (u32{bytes[i]} << 8U) | u32{bytes[i + 1]};
    };
    for (usize i = 0; i + 1 < bytes.size(); i += 2) {
        const u32 u = unit(i);
        if (u >= 0xD800U && u < 0xDC00U && i + 3 < bytes.size()) {
            const u32 low = unit(i + 2);
            if (low >= 0xDC00U && low < 0xE000U) {
                append_utf8(out, 0x10000U + ((u - 0xD800U) << 10U) + (low - 0xDC00U));
                i += 2;
                continue;
            }
        }
        append_utf8(out, u >= 0xD800U && u < 0xE000U ? 0xFFFDU : u);
    }
    return out;
}

/// Encodes UTF-8 text as UTF-16 little-endian. A bad UTF-8 sequence gives U+FFFD.
std::vector<u8> utf8_to_utf16le(std::string_view text) {
    std::vector<u8> out;
    out.reserve(text.size() * 2);
    const auto put = [&out](u32 unit) {
        out.push_back(static_cast<u8>(unit));
        out.push_back(static_cast<u8>(unit >> 8U));
    };
    for (usize i = 0; i < text.size();) {
        const auto c = static_cast<u8>(text[i]);
        u32 cp = 0xFFFDU;
        usize n = 1;
        if (c < 0x80U) {
            cp = c;
        } else if ((c & 0xE0U) == 0xC0U && i + 1 < text.size()) {
            cp = ((c & 0x1FU) << 6U) | (static_cast<u8>(text[i + 1]) & 0x3FU);
            n = 2;
        } else if ((c & 0xF0U) == 0xE0U && i + 2 < text.size()) {
            cp = ((c & 0x0FU) << 12U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 6U) |
                 (static_cast<u8>(text[i + 2]) & 0x3FU);
            n = 3;
        } else if ((c & 0xF8U) == 0xF0U && i + 3 < text.size()) {
            cp = ((c & 0x07U) << 18U) | ((static_cast<u8>(text[i + 1]) & 0x3FU) << 12U) |
                 ((static_cast<u8>(text[i + 2]) & 0x3FU) << 6U) | (static_cast<u8>(text[i + 3]) & 0x3FU);
            n = 4;
        }
        i += n;
        if (cp >= 0x10000U) {
            cp -= 0x10000U;
            put(0xD800U + (cp >> 10U));
            put(0xDC00U + (cp & 0x3FFU));
        } else {
            put(cp);
        }
    }
    return out;
}

/// Finds the encoding of a header text from its first bytes.
std::string decode_text(std::span<const u8> bytes) {
    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        return utf16_to_utf8(bytes.subspan(2), true);
    }
    if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        return utf16_to_utf8(bytes.subspan(2), false);
    }
    if (bytes.size() >= 2 && bytes[1] == 0 && bytes[0] != 0) {
        return utf16_to_utf8(bytes, true);
    }
    std::string out;
    out.reserve(bytes.size());
    for (const u8 b : bytes) {
        if (b == 0) {
            break;
        }
        append_utf8(out, b);
    }
    return out;
}

/// Tells if zlib was found when the library was built.
bool have_zlib() noexcept {
    return DC_FS_HAVE_ZLIB != 0;
}

/// Expands a zlib stream in steps, up to a limit.
Result<std::vector<u8>> inflate(std::span<const u8> packed, u64 limit) {
#if DC_FS_HAVE_ZLIB
    z_stream z{};
    if (inflateInit(&z) != Z_OK) {
        return fail(ErrorCode::internal, "zlib did not start");
    }
    std::vector<u8> out;
    std::array<u8, 16384> buffer{};
    z.next_in = const_cast<Bytef*>(packed.data());
    z.avail_in = static_cast<uInt>(packed.size());
    int rc = Z_OK;
    while (rc == Z_OK) {
        z.next_out = buffer.data();
        z.avail_out = static_cast<uInt>(buffer.size());
        rc = ::inflate(&z, Z_NO_FLUSH);
        out.insert(out.end(), buffer.data(), buffer.data() + (buffer.size() - z.avail_out));
        if (out.size() > limit) {
            inflateEnd(&z);
            return fail(ErrorCode::parse, "A compressed section of the EWF image is too large");
        }
        if (rc == Z_OK && z.avail_in == 0 && z.avail_out != 0) {
            break;
        }
    }
    inflateEnd(&z);
    if (rc != Z_STREAM_END && rc != Z_OK) {
        return fail(ErrorCode::parse, "A compressed section of the EWF image is damaged");
    }
    return out;
#else
    (void)packed;
    (void)limit;
    return fail(ErrorCode::unsupported, "This build has no zlib to read EWF images");
#endif
}

/// Expands one zlib stream into a buffer of known size.
Result<usize> inflate_into(std::span<const u8> packed, std::span<u8> out) {
#if DC_FS_HAVE_ZLIB
    z_stream z{};
    if (inflateInit(&z) != Z_OK) {
        return fail(ErrorCode::internal, "zlib did not start");
    }
    z.next_in = const_cast<Bytef*>(packed.data());
    z.avail_in = static_cast<uInt>(packed.size());
    z.next_out = out.data();
    z.avail_out = static_cast<uInt>(out.size());
    const int rc = ::inflate(&z, Z_FINISH);
    const usize made = out.size() - z.avail_out;
    inflateEnd(&z);
    if (rc != Z_STREAM_END) {
        return fail(ErrorCode::parse, "A compressed chunk of the EWF image is damaged");
    }
    return made;
#else
    (void)packed;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no zlib to read EWF images");
#endif
}

/// Compresses a buffer in one step.
Result<std::vector<u8>> deflate(std::span<const u8> data, int level) {
#if DC_FS_HAVE_ZLIB
    uLongf n = compressBound(static_cast<uLong>(data.size()));
    std::vector<u8> out(n);
    if (compress2(out.data(), &n, data.data(), static_cast<uLong>(data.size()), level) != Z_OK) {
        return fail(ErrorCode::internal, "zlib could not compress");
    }
    out.resize(n);
    return out;
#else
    (void)data;
    (void)level;
    return fail(ErrorCode::unsupported, "This build has no zlib to write EWF images");
#endif
}

/// Finds a tag and gives the value at the same position.
std::string MainValues::get(std::string_view tag) const {
    for (usize i = 0; i < tags.size(); ++i) {
        if (tags[i] == tag) {
            return i < values.size() ? values[i] : std::string{};
        }
    }
    return {};
}

/// Cuts text at each "\n" and removes one "\r" at the end of each line.
std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    usize at = 0;
    while (at < text.size()) {
        usize end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
        at = end + 1;
    }
    return lines;
}

/// Cuts a line at each tab; an empty line gives one empty value.
std::vector<std::string> split_tabs(std::string_view line) {
    std::vector<std::string> parts;
    usize at = 0;
    while (true) {
        const usize end = line.find('\t', at);
        if (end == std::string_view::npos) {
            parts.emplace_back(line.substr(at));
            break;
        }
        parts.emplace_back(line.substr(at, end - at));
        at = end + 1;
    }
    return parts;
}

/// Finds the line "main" and takes the tags and the values of the two lines after it.
MainValues parse_main(std::string_view text) {
    MainValues v;
    const auto lines = split_lines(text);
    for (usize i = 0; i + 2 < lines.size(); ++i) {
        if (lines[i] == "main") {
            v.tags = split_tabs(lines[i + 1]);
            v.values = split_tabs(lines[i + 2]);
            break;
        }
    }
    return v;
}

/// Copies the known tags of EWF (a, c, n, e, t, md, sn, l, av, ov, m, u) and EWF2 (nm, cn, en, ex, nt, md, sn, lb, av,
/// os, tt, at) into the case facts. A tag that is not there keeps the earlier value.
void apply_case(const MainValues& values, EwfCase& info) {
    const auto take = [&values](std::string& to, std::initializer_list<std::string_view> tags) {
        for (const auto tag : tags) {
            if (std::find(values.tags.begin(), values.tags.end(), tag) != values.tags.end()) {
                to = values.get(tag);
                return;
            }
        }
    };
    take(info.description, {"a", "nm"});
    take(info.case_number, {"c", "cn"});
    take(info.evidence_number, {"n", "en"});
    take(info.examiner, {"e", "ex"});
    take(info.notes, {"t", "nt"});
    take(info.model, {"md"});
    take(info.serial, {"sn"});
    take(info.label, {"l", "lb"});
    take(info.app_version, {"av"});
    take(info.os, {"ov", "os"});
    take(info.acquired, {"m", "tt"});
    take(info.system_date, {"u", "at"});
}

/// Makes 16 random bytes with the version 4 and variant bits of RFC 4122.
std::array<u8, 16> random_guid() {
    std::random_device rd;
    std::mt19937_64 gen((u64{rd()} << 32U) ^ rd() ^ static_cast<u64>(now_seconds()));
    std::array<u8, 16> g{};
    for (auto& b : g) {
        b = static_cast<u8>(gen());
    }
    g[6] = static_cast<u8>((g[6] & 0x0FU) | 0x40U);
    g[8] = static_cast<u8>((g[8] & 0x3FU) | 0x80U);
    return g;
}

/// Tests each byte for zero.
bool all_zero(std::span<const u8> bytes) noexcept {
    return std::all_of(bytes.begin(), bytes.end(), [](u8 b) { return b == 0; });
}

/// Gives 0 to 15 for 0-9, a-f and A-F.
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Parses a decimal integer with an optional "-".
s64 parse_int(std::string_view text, s64 fallback) noexcept {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    s64 v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (ec != std::errc{} || end == text.data()) {
        return fallback;
    }
    return v;
}

namespace {

/// Converts POSIX seconds to a civil date in UTC (the days-from-civil algorithm of Howard Hinnant, public domain).
DateTime civil(s64 seconds) {
    const s64 days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
    const s64 rest = seconds - days * 86400;
    const s64 z = days + 719468;
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 d = doy - (153 * mp + 2) / 5 + 1;
    const s64 m = mp < 10 ? mp + 3 : mp - 9;
    const s64 y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    DateTime t;
    t.year = static_cast<int>(y);
    t.month = static_cast<int>(m);
    t.day = static_cast<int>(d);
    t.hour = static_cast<int>(rest / 3600);
    t.minute = static_cast<int>((rest / 60) % 60);
    t.second = static_cast<int>(rest % 60);
    return t;
}

}  // namespace

/// Writes the fields of the civil date with spaces between them.
std::string header_date(s64 seconds) {
    const DateTime t = civil(seconds);
    return std::to_string(t.year) + " " + std::to_string(t.month) + " " + std::to_string(t.day) + " " +
           std::to_string(t.hour) + " " + std::to_string(t.minute) + " " + std::to_string(t.second);
}

/// Gives the civil date, or an empty date for 0.
DateTime date_of(s64 seconds) {
    return seconds == 0 ? DateTime{} : civil(seconds);
}

/// Reads the system clock.
s64 now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace dc::fs::ewf

namespace dc::fs {

/// Gives the names of the media types.
const char* to_string(EwfMedia media) noexcept {
    switch (media) {
        case EwfMedia::removable: return "Removable drive";
        case EwfMedia::fixed: return "Fixed disk";
        case EwfMedia::optical: return "Optical disc";
        case EwfMedia::logical: return "Logical evidence";
        case EwfMedia::memory: return "Memory";
    }
    return "Unknown";
}

/// Counts .x01 to .x99, then two or three letters: the first letter starts at the letter of the format.
std::string ewf_segment_extension(usize number, int version, bool logical, bool smart) {
    if (number == 0) {
        return {};
    }
    if (version == 2) {
        // .Ex01 to .Ex99, then .ExAA to .ExZZ, .EyAA to .EzZZ.
        const char first = logical ? 'L' : 'E';
        if (number <= 99) {
            std::string s = "." + std::string(1, first) + "x";
            s += static_cast<char>('0' + number / 10);
            s += static_cast<char>('0' + number % 10);
            return s;
        }
        usize n = number - 100;
        if (n >= 3 * 26 * 26) {
            return {};
        }
        std::string s = "." + std::string(1, first);
        s += static_cast<char>(usize{'x'} + n / (26 * 26));
        n %= 26 * 26;
        s += static_cast<char>(usize{'A'} + n / 26);
        s += static_cast<char>(usize{'A'} + n % 26);
        return s;
    }
    const char first = smart ? 's' : (logical ? 'L' : 'E');
    const char base = smart ? 'a' : 'A';
    if (number <= 99) {
        std::string s = "." + std::string(1, first);
        s += static_cast<char>('0' + number / 10);
        s += static_cast<char>('0' + number % 10);
        return s;
    }
    usize n = number - 100;
    const usize letters = static_cast<usize>((smart ? 'z' : 'Z') - first + 1);
    if (n >= letters * 26 * 26) {
        return {};
    }
    std::string s = ".";
    s += static_cast<char>(static_cast<usize>(first) + n / (26 * 26));
    n %= 26 * 26;
    s += static_cast<char>(static_cast<usize>(base) + n / 26);
    s += static_cast<char>(static_cast<usize>(base) + n % 26);
    return s;
}

}  // namespace dc::fs

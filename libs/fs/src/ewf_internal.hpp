// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shared parts of the EWF reader and writers: little-endian fields, UTF-16 text, zlib, the text of the header
/// sections and the serialized objects, and the constants of the format.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs::ewf {

/// The signature of an E01 or S01 segment file (EWF version 1).
inline constexpr std::array<u8, 8> kEvf1{'E', 'V', 'F', 0x09, 0x0D, 0x0A, 0xFF, 0x00};
/// The signature of an L01 segment file (EWF version 1).
inline constexpr std::array<u8, 8> kLvf1{'L', 'V', 'F', 0x09, 0x0D, 0x0A, 0xFF, 0x00};
/// The signature of an Ex01 segment file (EWF version 2).
inline constexpr std::array<u8, 8> kEvf2{'E', 'V', 'F', '2', 0x0D, 0x0A, 0x81, 0x00};
/// The signature of an Lx01 segment file (EWF version 2).
inline constexpr std::array<u8, 8> kLef2{'L', 'E', 'F', '2', 0x0D, 0x0A, 0x81, 0x00};

/// The bytes of the file header of a version 1 segment file.
inline constexpr usize kHeader1Bytes = 13;
/// The bytes of the file header of a version 2 segment file.
inline constexpr usize kHeader2Bytes = 32;
/// The bytes of a version 1 section descriptor.
inline constexpr usize kDescriptor1Bytes = 76;
/// The bytes of a version 2 section descriptor.
inline constexpr usize kDescriptor2Bytes = 64;
/// The bytes of the volume section data of EnCase and FTK Imager.
inline constexpr usize kVolumeBytes = 1052;
/// The bytes of the volume section data of the original EWF specification (SMART).
inline constexpr usize kSmartVolumeBytes = 94;
/// The most entries of one version 1 table that all readers take.
inline constexpr u32 kTableEntries1 = 16375;
/// The largest metadata section that the reader takes, against damaged files.
inline constexpr u64 kMaxMetadataBytes = 64ULL << 20U;
/// The largest chunk that the reader takes.
inline constexpr u64 kMaxChunkBytes = 64ULL << 20U;

/// The section types of version 2.
enum Section2 : u32 {
    kDeviceInfo = 0x01,
    kCaseData = 0x02,
    kSectorData = 0x03,
    kSectorTable = 0x04,
    kErrorTable = 0x05,
    kSessionTable = 0x06,
    kMd5Hash = 0x08,
    kSha1Hash = 0x09,
    kEncryptionKeys = 0x0B,
    kNext = 0x0D,
    kDone = 0x0F,
    kSingleFiles = 0x20,
};

/// The chunk flags of a version 2 sector table entry.
enum ChunkFlag2 : u32 {
    kCompressed = 0x01,
    kChecksummed = 0x02,
    kPatternFill = 0x04,
};

/// Reads a little-endian 16-bit value.
[[nodiscard]] inline u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}
/// Reads a little-endian 32-bit value.
[[nodiscard]] inline u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}
/// Reads a little-endian 64-bit value.
[[nodiscard]] inline u64 le64(const u8* p) noexcept {
    return u64{le32(p)} | (u64{le32(p + 4)} << 32U);
}
/// Writes a little-endian 16-bit value.
inline void put16(u8* p, u16 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}
/// Writes a little-endian 32-bit value.
inline void put32(u8* p, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8U * static_cast<u32>(i)));
    }
}
/// Writes a little-endian 64-bit value.
inline void put64(u8* p, u64 v) noexcept {
    put32(p, static_cast<u32>(v));
    put32(p + 4, static_cast<u32>(v >> 32U));
}

/// Gives the Adler-32 checksum of bytes.
[[nodiscard]] u32 adler32(std::span<const u8> bytes) noexcept;

/// Gives UTF-8 text from UTF-16 code units in bytes. little tells the byte order. An unpaired surrogate gives U+FFFD.
[[nodiscard]] std::string utf16_to_utf8(std::span<const u8> bytes, bool little);
/// Gives UTF-16 little-endian bytes of UTF-8 text, without a byte order mark.
[[nodiscard]] std::vector<u8> utf8_to_utf16le(std::string_view text);
/// Gives the UTF-8 text of a header text: UTF-16 with a byte order mark, UTF-16 little-endian without one (when the
/// second byte is zero), or 8-bit text (taken as Latin-1).
[[nodiscard]] std::string decode_text(std::span<const u8> bytes);

/// Tells if the build has zlib.
[[nodiscard]] bool have_zlib() noexcept;
/// Expands zlib data. It fails with parse for bad data, and with unsupported without zlib.
[[nodiscard]] Result<std::vector<u8>> inflate(std::span<const u8> packed, u64 limit = kMaxMetadataBytes);
/// Expands zlib data into out and gives the bytes made. It fails with parse for bad data or more than out holds.
[[nodiscard]] Result<usize> inflate_into(std::span<const u8> packed, std::span<u8> out);
/// Compresses bytes with zlib at a level (1 to 9). It fails with unsupported without zlib.
[[nodiscard]] Result<std::vector<u8>> deflate(std::span<const u8> data, int level);

/// The values of the "main" category of a header text or of a serialized object: the tags of one line and the
/// values of the next line.
struct MainValues {
    std::vector<std::string> tags;    ///< The tags, for example "c", "n", "a".
    std::vector<std::string> values;  ///< The values, in the order of the tags.

    /// Gives the value of a tag, or an empty text.
    [[nodiscard]] std::string get(std::string_view tag) const;
};

/// Splits text into lines at "\n"; a "\r" at the end of a line is removed.
[[nodiscard]] std::vector<std::string> split_lines(std::string_view text);
/// Splits a line at tabs.
[[nodiscard]] std::vector<std::string> split_tabs(std::string_view line);
/// Gives the values of the "main" category of a header text, or no tags when it has none.
[[nodiscard]] MainValues parse_main(std::string_view text);
/// Puts the values of a header text (EWF tags or EWF2 tags) into the case facts.
void apply_case(const MainValues& values, EwfCase& info);

/// Gives a random GUID (version 4) for the identifier of a segment file set.
[[nodiscard]] std::array<u8, 16> random_guid();
/// Tells if all bytes are zero.
[[nodiscard]] bool all_zero(std::span<const u8> bytes) noexcept;
/// Gives the value of a hexadecimal digit, or -1.
[[nodiscard]] int hex_value(char c) noexcept;
/// Gives the bytes of a hexadecimal digest, or no value for a bad length, bad digits or all zeros.
template <usize N>
[[nodiscard]] std::optional<std::array<u8, N>> digest_from_hex(std::string_view hex) {
    if (hex.size() != N * 2) {
        return std::nullopt;
    }
    std::array<u8, N> out{};
    for (usize i = 0; i < N; ++i) {
        const int hi = hex_value(hex[2 * i]);
        const int lo = hex_value(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<u8>((hi << 4) | lo);
    }
    if (all_zero(out)) {
        return std::nullopt;
    }
    return out;
}
/// Parses a decimal integer, or gives fallback.
[[nodiscard]] s64 parse_int(std::string_view text, s64 fallback = 0) noexcept;

/// Gives "Y M D h m s" of POSIX seconds in UTC, as the header section keeps the dates.
[[nodiscard]] std::string header_date(s64 seconds);
/// Gives the date and time in UTC of POSIX seconds; 0 gives a date that is not set.
[[nodiscard]] DateTime date_of(s64 seconds);
/// Gives the current time in POSIX seconds.
[[nodiscard]] s64 now_seconds();

}  // namespace dc::fs::ewf

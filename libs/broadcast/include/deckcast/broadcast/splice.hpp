// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The markers of the advert breaks. A network or a web player replaces the adverts between two markers. The format is
/// SCTE 35 (Digital Program Insertion Cueing Message), which TV streams and web streams use.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/rundown.hpp>

#include <optional>
#include <span>
#include <vector>

namespace dc::broadcast {

/// The adverts that play one after the other.
struct AdBreak {
    s64 starts_ms{0};  ///< The start of the first advert, UTC.
    s64 ends_ms{0};    ///< The end of the last advert, UTC.
    usize adverts{0};  ///< The number of adverts.

    friend bool operator==(const AdBreak&, const AdBreak&) = default;
};

/// Finds the advert breaks of a rundown. Graphics do not divide a break.
/// @param items  The items in the order of their start, for example from RundownRunner::forecast().
[[nodiscard]] std::vector<AdBreak> find_breaks(std::span<const RundownItem> items);

/// The splice_insert command of SCTE 35: the start or the end of a break.
struct SpliceInsert {
    u32 event_id{0};            ///< The key of the break. The start and the end have the same key.
    bool cancel{false};         ///< Takes back an earlier message with this key. The other values have no effect.
    bool out_of_network{true};  ///< True for the start of a break, and false for the end.
    std::optional<u64> pts;     ///< The time in the stream, 90 kHz, 33 bits. Without it, the change is now.
    std::optional<u64> length;  ///< The length of the break, 90 kHz, 33 bits.
    bool auto_return{false};    ///< The break ends after its length, also without a second message.
    u16 program_id{0};          ///< The key of the program in the stream.
    u8 avail{0};                ///< The number of this part of the break, or 0.
    u8 avails{0};               ///< The number of parts of the break, or 0.

    friend bool operator==(const SpliceInsert&, const SpliceInsert&) = default;
};

/// Makes a full splice_info_section with its checksum. A stream (MPEG-TS) has these bytes in a section, and a web
/// playlist (HLS) has them as hexadecimal or Base64 text.
[[nodiscard]] std::vector<u8> encode_splice(const SpliceInsert& splice);

/// Reads a splice_info_section with a splice_insert command. It adds the pts_adjustment of the section to the time.
/// Descriptors are ignored.
/// @return ErrorCode::parse for bad data, and ErrorCode::unsupported for encrypted data, for a different command and
///         for a splice of single components.
[[nodiscard]] Result<SpliceInsert> decode_splice(std::span<const u8> section);

/// Gives a time or a length in the 90 kHz clock of a stream. The clock starts again after 2^33 ticks (26.5 hours).
/// @param ms  The time after the zero of the stream clock. A negative value gives 0.
[[nodiscard]] constexpr u64 to_pts(s64 ms) noexcept {
    return ms > 0 ? (static_cast<u64>(ms) * 90) & 0x1'FFFF'FFFFU : 0;
}

}  // namespace dc::broadcast

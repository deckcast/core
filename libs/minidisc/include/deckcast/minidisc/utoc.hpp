// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The MiniDisc UTOC (user table of contents): sector 0 (the fragments of each track and the free
/// list), sector 1 (the half-width titles) and sector 2 (the recording dates). See
/// dub/clean-room/minidisc-format.md, section 8.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::minidisc {

/// The size of one UTOC sector, in bytes.
inline constexpr usize utoc_sector_size = 2336;

/// The audio sectors in one cluster.
inline constexpr s32 sectors_per_cluster = 32;

/// The sound units (212 bytes, one channel of SP) in one sector.
inline constexpr s32 units_per_sector = 11;

/// The sound units in one cluster.
inline constexpr s32 units_per_cluster = sectors_per_cluster * units_per_sector;

/// The bits of the mode byte of a fragment.
namespace mode_bit {
inline constexpr u8 emphasis = 0x01;      ///< Pre-emphasis.
inline constexpr u8 stereo = 0x02;        ///< SP stereo or LP2. Clear: SP mono or LP4.
inline constexpr u8 sp = 0x04;            ///< SP. Clear: LP2 or LP4.
inline constexpr u8 not_audio = 0x10;     ///< The fragment is not audio.
inline constexpr u8 scms_mask = 0x60;     ///< The SCMS copy bits.
inline constexpr u8 write_enable = 0x80;  ///< Set: the fragment can be changed.
}  // namespace mode_bit

/// A place on the disc: a cluster, a sector in the cluster and a sound unit in the sector.
struct DiscAddress {
    s32 cluster{0};  ///< 0 to 16383.
    s32 sector{0};   ///< 0 to 63. Audio uses 0 to 31.
    s32 unit{0};     ///< 0 to 15. Audio uses 0 to 10.

    /// Gives the position as a count of sound units from the start of the disc.
    [[nodiscard]] constexpr s64 linear() const noexcept {
        return (static_cast<s64>(cluster) * sectors_per_cluster + sector) * units_per_sector + unit;
    }

    /// Compares two addresses member by member.
    friend constexpr bool operator==(const DiscAddress&, const DiscAddress&) = default;
};

/// Makes the 3 bytes of a disc address.
[[nodiscard]] std::array<u8, 3> pack_address(const DiscAddress& address) noexcept;

/// Reads the 3 bytes of a disc address.
[[nodiscard]] DiscAddress unpack_address(std::span<const u8, 3> bytes) noexcept;

/// Gives the address of a count of sound units from the start of the disc.
[[nodiscard]] DiscAddress address_from_linear(s64 units) noexcept;

/// One continuous part of a track, or of the free space.
struct Fragment {
    DiscAddress start;  ///< The first sound unit.
    DiscAddress end;    ///< The last sound unit (included).
    u8 mode{0};         ///< The mode bits (see mode_bit).

    /// Gives the number of sound units in the fragment.
    [[nodiscard]] constexpr s64 units() const noexcept { return end.linear() - start.linear() + 1; }
};

/// A recording date of UTOC sector 2.
struct RecordDate {
    s32 year{0};       ///< The two digits of the year, as on the disc (0 to 99).
    s32 month{1};      ///< 1 to 12.
    s32 day{1};        ///< 1 to 31.
    s32 hour{0};       ///< 0 to 23.
    s32 minute{0};     ///< 0 to 59.
    s32 second{0};     ///< 0 to 59.
    u16 signature{0};  ///< The signature of the device that recorded the track.
};

/// A track of the UTOC.
struct UtocTrack {
    std::vector<Fragment> fragments;  ///< The parts of the track, in play order.
    std::string title;                ///< The half-width title. Empty when the track has no title.
    std::optional<RecordDate> date;   ///< The recording date, when sector 2 has one.

    /// Gives the number of sound units of the track.
    [[nodiscard]] s64 units() const noexcept;

    /// Gives the mode bits of the first fragment, or 0 for a track without fragments.
    [[nodiscard]] u8 mode() const noexcept { return fragments.empty() ? 0 : fragments.front().mode; }
};

/// The contents of UTOC sectors 0, 1 and 2.
struct Utoc {
    u16 signature{0};                     ///< The signature of the last device that changed the UTOC.
    std::vector<UtocTrack> tracks;        ///< The tracks, track 1 first.
    std::vector<Fragment> free_list;      ///< The free space that the UTOC lists.
    std::string disc_title;               ///< The half-width disc title, with the group text.
    std::optional<RecordDate> disc_date;  ///< The date in slot 0 of sector 2.
    std::vector<std::string> warnings;    ///< Problems that do not stop a reader, for example a link loop.
};

/// Reads UTOC sector 0 into utoc: the signature, the tracks and the free list. Titles and dates
/// stay as they are. It fails with parse when the sector is not 2336 bytes or when a track map
/// entry is not valid.
[[nodiscard]] Result<void> parse_utoc0(std::span<const u8> sector, Utoc& utoc);

/// Reads UTOC sector 1 into utoc: the disc title and the track titles. Call parse_utoc0() first,
/// so that the tracks exist.
[[nodiscard]] Result<void> parse_utoc1(std::span<const u8> sector, Utoc& utoc);

/// Reads UTOC sector 2 into utoc: the recording dates. Call parse_utoc0() first.
[[nodiscard]] Result<void> parse_utoc2(std::span<const u8> sector, Utoc& utoc);

/// Reads the three sectors in one call.
[[nodiscard]] Result<Utoc> parse_utoc(std::span<const u8> sector0, std::span<const u8> sector1,
                                      std::span<const u8> sector2);

/// Makes UTOC sector 0. The bytes that this document does not know come from base (an earlier
/// sector 0 of the same disc), or are 0 when base is empty. It fails with invalid_argument when the
/// tracks and the free list need more than 255 fragments, or with more than 255 tracks.
[[nodiscard]] Result<std::vector<u8>> make_utoc0(const Utoc& utoc, std::span<const u8> base = {});

/// Makes UTOC sector 1. It fails with invalid_argument when the titles need more than 255 cells or
/// when a title has characters other than printable ASCII.
[[nodiscard]] Result<std::vector<u8>> make_utoc1(const Utoc& utoc, std::span<const u8> base = {});

/// Makes UTOC sector 2.
[[nodiscard]] Result<std::vector<u8>> make_utoc2(const Utoc& utoc, std::span<const u8> base = {});

}  // namespace dc::minidisc

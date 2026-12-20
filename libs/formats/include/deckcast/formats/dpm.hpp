// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DPM (data position measurement) data: the angle of the sectors of a disc, and the ".dpm" file that keeps it
/// beside an image. dc_cd measures the angles with timed reads (see deckcast/cd/dpm.hpp).
///
/// The data has the layout of the DPM block of an Alcohol 120% MDS file: a start sector, a resolution (sectors
/// from one entry to the next) and one entry for each sector start + (i + 1) × resolution. An entry is the angle of
/// its sector from the start sector, in 1/256 turns, with the whole turns (it only grows). Between two entries the
/// angle is linear.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <vector>

namespace dc::formats {

/// The steps of one turn in a DPM entry.
inline constexpr f64 kDpmStepsPerTurn = 256.0;

/// The angles of the sectors of a disc.
struct DpmData {
    s32 start{0};              ///< The sector at angle 0.
    u32 resolution{0};         ///< The sectors from one entry to the next.
    std::vector<u32> entries;  ///< The angle of sector start + (i + 1) × resolution, in 1/256 turns.

    /// Tells if the data has no entries.
    [[nodiscard]] bool empty() const noexcept { return entries.empty() || resolution == 0; }
    /// Gives the sector after the last sector with an angle: the sector of the entry after the last entry.
    [[nodiscard]] s32 end() const noexcept;
    /// Gives the turns from the start sector to a sector, or nothing for a sector outside start to end().
    [[nodiscard]] std::optional<f64> turns(s32 lba) const noexcept;
    /// Gives the turns for each sector (the density of the track) at a sector, or nothing outside start to end().
    [[nodiscard]] std::optional<f64> density(s32 lba) const noexcept;
    /// Gives the sector (with a fraction) at the turns from the start sector: the inverse of turns(). Turns past the
    /// last entry use the density of the last entries; negative turns give nothing.
    [[nodiscard]] std::optional<f64> lba_at(f64 turns) const noexcept;
};

/// Writes DPM data as a text file: "DeckCast DPM 1", "start N", "resolution N", "entries N", then the entries.
[[nodiscard]] Result<void> write_dpm_file(const std::filesystem::path& file, const DpmData& data);

/// Reads a DPM file of write_dpm_file(). It fails with not_found for a missing file and with parse for a file
/// that is not a DPM file, or whose entries do not grow.
[[nodiscard]] Result<DpmData> read_dpm_file(const std::filesystem::path& file);

/// Gives the DPM file of an image: the image file with the extension ".dpm".
[[nodiscard]] std::filesystem::path dpm_file_for(const std::filesystem::path& image);

}  // namespace dc::formats

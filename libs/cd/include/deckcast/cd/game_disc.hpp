// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Game discs that a drive cannot read with its usual commands: Xbox and Xbox 360 discs in a drive with the Kreon
/// firmware, and GameCube and Wii discs in an LG GDR drive. open_game_disc() finds such a disc and gives a DiscReader,
/// so that a task reads it as it reads a DVD.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/disc_reader.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

class Drive;

/// The kind of a game disc that needs its own reader.
enum class GameDiscKind {
    xbox,      ///< Xbox.
    xbox_360,  ///< Xbox 360.
    gamecube,  ///< GameCube.
    wii,       ///< Wii, with one layer or two.
};

/// Gives the name of the console, for example "Xbox 360".
[[nodiscard]] const char* game_disc_name(GameDiscKind kind) noexcept;

/// A part of a disc.
struct SectorRange {
    s32 first{0};  ///< The first sector.
    s32 end{0};    ///< The sector after the last sector.

    /// Compares the two sectors.
    [[nodiscard]] bool operator==(const SectorRange&) const = default;
};

/// The sectors of an Xbox or Xbox 360 disc that only a console can read, from the security sector of the disc.
struct XboxSecurity {
    GameDiscKind kind{GameDiscKind::xbox_360};  ///< The console.
    std::vector<SectorRange> ranges;            ///< The protected sectors, in order of the disc.
};

/// Reads the table of protected sectors.
/// @param sector   The security sector, 2048 bytes.
/// @param sectors  The number of sectors of the disc. A range that is not on the disc is not used.
/// It fails with parse when the sector is not from a known type of Xbox disc.
[[nodiscard]] Result<XboxSecurity> parse_xbox_security(std::span<const u8> sector, s32 sectors);

/// A game disc in a drive.
struct GameDisc {
    GameDiscKind kind{GameDiscKind::xbox};  ///< The console.
    s32 sectors{0};                         ///< The number of sectors of 2048 bytes.
    std::vector<SectorRange> blank;         ///< The protected sectors, which the reader gives as zeros.
    std::string note;                       ///< A text for the user when a part can fail, or an empty text.
    std::unique_ptr<DiscReader> reader;     ///< Reads the sectors with read_data(). The drive must stay open.
};

/// Looks for a game disc that needs its own reader. The function sends the special commands only to a drive that can
/// know them: a TSSTcorp or Samsung drive (Kreon), or an LG GDR-8082N or GDR-8161B to GDR-8164B.
/// @param drive  The drive with the disc.
/// @return No value when the drive or the disc is not one of these: read the disc as usual. It fails when the drive
///         stops to answer.
[[nodiscard]] Result<std::optional<GameDisc>> open_game_disc(Drive& drive);

}  // namespace dc::cd

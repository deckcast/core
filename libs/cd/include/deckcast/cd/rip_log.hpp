// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The extraction log of a rip: the drive, the settings, the TOC and the result of each track.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/toc.hpp>

#include <optional>
#include <string>
#include <vector>

namespace dc::cd {

/// One track of a rip log.
struct RipLogTrack {
    TrackRip rip;                                 ///< The result of the rip.
    std::optional<AccurateRipMatch> accuraterip;  ///< The AccurateRip result, when the database was read.
    std::string file;                             ///< The output file, when there is one.
};

/// The content of a rip log.
struct RipLog {
    std::string program;                       ///< The program name and version.
    std::string date;                          ///< The date and time of the rip, as the program writes it.
    std::string artist;                        ///< The album artist, when known.
    std::string album;                         ///< The album title, when known.
    DriveIdentity drive;                       ///< The drive.
    RipOptions options;                        ///< The settings of the rip.
    bool c2_used{false};                       ///< True when the drive gave C2 pointers.
    Toc toc;                                   ///< The TOC.
    std::optional<AccurateRipId> accuraterip;  ///< The AccurateRip disc identity.
    bool accuraterip_found{false};             ///< True when the AccurateRip database has the disc.
    std::vector<RipLogTrack> tracks;           ///< The ripped tracks.
};

/// Writes an address as minutes, seconds and frames: "12:34.56".
[[nodiscard]] std::string format_msf(s32 sectors);

/// Writes a rip log as UTF-8 text with LF line ends.
[[nodiscard]] std::string format_rip_log(const RipLog& log);

}  // namespace dc::cd

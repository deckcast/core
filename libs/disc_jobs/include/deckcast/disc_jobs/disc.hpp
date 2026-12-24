// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The facts of the disc in a drive: the TOC, CD-TEXT, the pregaps, ISRCs and catalogue number from
/// the Q sub-channel, and the disc IDs of AccurateRip, MusicBrainz and freedb.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/copy.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>
#include <deckcast/net/metadata.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The facts of one disc.
struct DiscInfo {
    cd::DriveIdentity drive;            ///< The drive. Empty for a disc that is not in a drive.
    cd::Toc toc;                        ///< The TOC.
    std::optional<cd::CdText> cd_text;  ///< The CD-TEXT, when the disc has it.
    std::vector<s32> pregaps;           ///< The pregap of each audio track, in sectors. 0 when not scanned.
    std::vector<std::string> isrcs;     ///< The ISRC of each audio track, or empty.
    std::string mcn;                    ///< The catalogue number (UPC/EAN) from the Q sub-channel, or empty.
    bool gaps_scanned{false};           ///< True when the pregaps came from a scan of the Q sub-channel.
    std::string scan_note;              ///< Why the scan did not run or failed, for the log. Empty when it ran.
    cd::AccurateRipId accuraterip;      ///< The AccurateRip disc identity.
    std::string musicbrainz_id;         ///< The MusicBrainz disc ID.
    u32 freedb_id{0};                   ///< The freedb disc ID.
    std::optional<CdgFormat> cdg;       ///< The CD+G format, when the disc has CD+G graphics.
    /// The media profile of GET CONFIGURATION (for example cd::profile::dvd_rom), or 0 when it is not known.
    u16 profile{0};

    /// Tells if the disc is a DVD or a BD: a disc of 2048-byte sectors that a program reads to an ISO file.
    [[nodiscard]] bool dvd_or_bd() const;

    /// Gives the number of the first audio track, or 0 when there is none.
    [[nodiscard]] int first_audio_track() const;
    /// Gives the number of audio tracks.
    [[nodiscard]] int audio_track_count() const;
    /// Tells if the disc needs an image rip: it has no audio track, or it is a CD-i disc.
    [[nodiscard]] bool needs_image() const;
    /// Gives a short English name of the kind of disc, for example "Audio CD", "CD+G", "CD-i" or "Data CD".
    [[nodiscard]] std::string kind() const;
};

/// Makes the MusicBrainz TOC of a disc: the audio tracks of the first session, with the 150-sector
/// lead-in added to each offset.
[[nodiscard]] net::DiscToc to_disc_toc(const cd::Toc& toc);

/// Makes the disc facts from a TOC, the Q sub-channel and the CD-TEXT. When q is empty, or the scan
/// fails or is not supported, the pregaps are 0 and scan_note tells why. It fails with
/// invalid_argument for a TOC that is not valid or has no audio track, and with conflict when
/// progress cancels.
[[nodiscard]] Result<DiscInfo> identify_disc(const cd::Toc& toc, const cd::QSource& q,
                                             std::optional<cd::CdText> cd_text, const cd::ScanOptions& scan = {},
                                             const cd::CopyProgress& progress = {});

/// Reads the disc in a drive: the drive identity, the best TOC, the CD-TEXT, the Q sub-channel
/// scan and the CD+G check (detect_cdg()). It fails with the error of the drive (not_found when there is no disc), and
/// like identify_disc().
[[nodiscard]] Result<DiscInfo> read_disc(cd::Drive& drive, const cd::ScanOptions& scan = {},
                                         const cd::CopyProgress& progress = {});

/// Tells if a drive gives C2 error pointers: it reads one sector at lba with C2 pointers. A drive
/// that refuses the read does not give them.
[[nodiscard]] bool drive_has_c2(cd::Drive& drive, s32 lba = 0);

}  // namespace dc::disc_jobs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The table of contents (TOC) of a CD, read from the responses of READ TOC/PMA/ATIP.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// The gap between the end of the audio session and the first track of the next session of an
/// enhanced CD (CD-Extra): 11400 sectors (lead-out, lead-in and pregap).
inline constexpr s32 session_gap_sectors = 11400;

/// One track of a TOC.
struct TocTrack {
    int number{0};               ///< The track number, 1 to 99.
    int session{1};              ///< The session, from 1.
    s32 lba{0};                  ///< The start sector (index 1). LBA 0 is MSF 00:02:00.
    bool audio{true};            ///< True for an audio track; false for a data track.
    bool pre_emphasis{false};    ///< True when the audio has 50/15 µs pre-emphasis.
    bool copy_permitted{false};  ///< The digital copy permitted flag.
    bool four_channel{false};    ///< True for four-channel audio (very rare).
};

/// The disc type of the first session, from the PSEC field of point A0h of the full TOC.
enum class DiscType : u8 {
    cd_da_or_rom = 0x00,  ///< An audio CD, or a CD-ROM with Mode 1 data.
    cd_i = 0x10,          ///< A CD-i disc (Green Book).
    cd_rom_xa = 0x20,     ///< A CD-ROM XA disc (Mode 2), also Video CD and Photo CD.
    unknown = 0xFF,       ///< The TOC had no A0h entry (format 0), or another value.
};

/// Gives the English name of a disc type, for example "CD-i".
[[nodiscard]] const char* to_string(DiscType type) noexcept;

/// The table of contents of a disc.
struct Toc {
    std::vector<TocTrack> tracks;  ///< The tracks, in order.
    s32 leadout{0};                ///< The start of the lead-out of the last session.
    /// The start of the lead-out of each session, when the TOC came from a full TOC. Otherwise empty.
    std::vector<s32> session_leadouts;
    /// The disc type of the first session. Only a full TOC has it.
    DiscType disc_type{DiscType::unknown};

    /// Gives the number of the first track, or 0 for an empty TOC.
    [[nodiscard]] int first_track() const noexcept { return tracks.empty() ? 0 : tracks.front().number; }

    /// Gives the number of the last track, or 0 for an empty TOC.
    [[nodiscard]] int last_track() const noexcept { return tracks.empty() ? 0 : tracks.back().number; }

    /// Gives the sector after the last sector of a track (an index into tracks). For the last track of
    /// a session that another session follows, this is the lead-out of that session.
    [[nodiscard]] s32 track_end(usize index) const noexcept;

    /// Gives the number of sectors of a track (an index into tracks).
    [[nodiscard]] s32 track_sectors(usize index) const noexcept {
        return index < tracks.size() ? track_end(index) - tracks[index].lba : 0;
    }

    /// Gives the indexes of the audio tracks.
    [[nodiscard]] std::vector<usize> audio_tracks() const;

    /// Gives the end of the audio: the lead-out, or for an enhanced CD (audio, then data in a later
    /// session) the lead-out of the audio session. Without a full TOC, the start of the data track
    /// minus session_gap_sectors is used.
    [[nodiscard]] s32 audio_leadout() const noexcept;

    /// Tells if the TOC is usable: 1 to 99 tracks in increasing order and a lead-out after the last track.
    [[nodiscard]] bool valid() const noexcept;
};

/// Reads the response of READ TOC format 0 (TOC) with LBA addresses: a 4-byte header and an 8-byte
/// descriptor for each track and for the lead-out (track AAh). This format has no session numbers:
/// a last track with data after audio tracks gets session 2 (an enhanced CD).
[[nodiscard]] Result<Toc> parse_toc(std::span<const u8> response);

/// The last session of a disc, from READ TOC format 1 (session information).
struct SessionInfo {
    int first_session{0};  ///< The number of the first complete session.
    int last_session{0};   ///< The number of the last complete session.
    int first_track{0};    ///< The number of the first track of the last session.
    s32 start{0};          ///< The start LBA of the first track of the last session.
    bool data{false};      ///< The first track of the last session is a data track.
};

/// Reads the response of READ TOC format 1 with LBA addresses: a 4-byte header and one 8-byte
/// descriptor. It fails with parse for a short response.
[[nodiscard]] Result<SessionInfo> parse_session_info(std::span<const u8> response);

/// Reads the response of READ TOC format 2 (full TOC): a 4-byte header and 11-byte descriptors
/// with the Q sub-channel entries of the lead-in of each session. It gives session numbers and the
/// lead-out of each session.
[[nodiscard]] Result<Toc> parse_full_toc(std::span<const u8> response);

/// Gives a length or a position in sectors as "m:ss.ff", the form of a track table. The minutes have no limit, and
/// "ff" is the sector in the second (00 to 74). A negative value gets a minus sign, for example "-0:02.00".
[[nodiscard]] std::string format_sector_time(s64 sectors);

}  // namespace dc::cd

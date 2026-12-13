// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Session-at-once writing of a disc image to a CD-R or CD-RW: audio, Mode 1 and Mode 2 tracks in one
/// or more sessions, from raw 2352-byte sectors. The writer sends one cue sheet (SEND CUE SHEET) for each
/// session. The drive makes the sync, the header and the EDC/ECC of the data sectors, and the P and Q
/// sub-channel. All sessions except the last one are written with multi-session 11b, so the next session
/// can follow. A session after the first must start where the drive gives the next writable address,
/// because the data of a disc image points to its own sectors.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace dc::cd {

/// The sector form of a track, which gives its data form in the cue sheet.
enum class SectorForm : u8 {
    audio,           ///< CD-DA. Data form 00h: 2352 bytes of audio.
    mode1,           ///< CD-ROM Mode 1. Data form 11h: the drive makes the sync, header and EDC/ECC.
    mode2_xa,        ///< CD-ROM XA or CD-i, Form 1 and Form 2. Data form 21h: the drive makes the sync and header.
    mode2_formless,  ///< CD-ROM Mode 2 without forms. Data form 31h: the drive makes the sync and header.
};

/// One track of an image to write. The addresses are LBAs of the disc.
struct RawTrack {
    SectorForm form{SectorForm::audio};  ///< The sector form.
    u8 control{0};                       ///< The control bits: 01h pre-emphasis, 02h copy permitted, 04h data.
    s32 pregap{0};                       ///< The first sector of index 0. The same as start without a pregap.
    s32 start{0};                        ///< The first sector of index 1.
    s32 end{0};                          ///< The sector after the last sector of the track.
    std::vector<s32> indexes;            ///< The first sector of index 2, 3, ... in increasing order.
    std::string isrc;                    ///< The ISRC: 12 characters (A-Z and 0-9), or empty.
};

/// One session of an image to write.
struct RawSession {
    u8 disc_type{0};               ///< The session format: 00h CD-DA or CD-ROM, 10h CD-i, 20h CD-ROM XA.
    std::vector<RawTrack> tracks;  ///< The tracks of the session, in order, with no space between them.
};

/// The layout of an image to write. The track numbers continue from one session to the next.
struct RawDiscLayout {
    std::vector<RawSession> sessions;  ///< 1 or more sessions with 1 to 99 tracks in all.
    std::string mcn;                   ///< The catalogue number (13 digits), or empty. Written in the first session.
};

/// Gives count raw 2352-byte sectors from the LBA first (count * 2352 bytes). The writer asks for each
/// sector from the start of the pregap of the first track of a session to the end of its last track,
/// in order. Sectors before the pregap of the first track of a session (the 2-second pregap that an image
/// often does not hold) are not asked for: the writer sends zeros. A failure stops the write.
using RawSectorSource = std::function<Result<void>(s32 first, std::span<u8> out)>;

/// The settings of an image write.
struct ImageBurnOptions {
    BurnOptions
        burn;  ///< The write speed, test write, underrun protection and the waits. The write offset is not used.
    bool keep_open{false};  ///< Write the last session with multi-session 11b too, so that a later session can follow.
};

/// Gives the data form of a sector form in the cue sheet (00h, 11h, 21h or 31h).
[[nodiscard]] u8 data_form_of(SectorForm form) noexcept;

/// Checks a layout. It fails with invalid_argument and a message that names the problem: no session, a
/// session with no track, more than 99 tracks, a track with pregap <= start <= each index < end not true,
/// a track that does not start at the end of the track before it in the same session, an index outside
/// its track, a session that does not start after the sessions before it, or a first track of the disc
/// that starts before LBA 0.
[[nodiscard]] Result<void> validate_raw_layout(const RawDiscLayout& layout);

/// Gives the first sector that the writer writes for a session: 150 sectors (the 2-second pregap) before
/// index 1 of its first track, or the start of the pregap of that track when it is longer.
[[nodiscard]] s32 session_write_start(const RawSession& session) noexcept;

/// Makes the cue sheet of SEND CUE SHEET for one session of a valid layout: the lead-in entry, the
/// catalogue number (with first_track 1 only), the ISRC, index 0 at session_write_start() for the first
/// track and at the pregap of each other track, index 1 and the other indexes, and the lead-out entry.
/// first_track is the number of the first track of the session.
[[nodiscard]] std::vector<u8> make_session_cue_sheet(const RawSession& session, int first_track,
                                                     const std::string& mcn);

/// Writes an image to a blank CD-R or CD-RW, one session at a time (session at once). For each session
/// it sets the Write Parameters page (write type SAO, the session format of the session, multi-session
/// 11b for each session except the last one, or for all with keep_open), sends the cue sheet, writes the
/// sectors from session_write_start() and sends SYNCHRONIZE CACHE, which closes the session. Before each
/// session after the first one, READ TRACK INFORMATION of the invisible track must give index 1 of its
/// first track as the next writable address. The progress gives 0 to 1. It fails with invalid_argument
/// for a bad layout or a disc that is too small, with conflict when the disc is not blank, when the drive
/// puts a session at another address, or when progress cancels, with parse when the drive gives no next
/// writable address, and with the failure of the drive or of the source.
[[nodiscard]] Result<void> write_image_disc(Drive& drive, const RawDiscLayout& layout, const RawSectorSource& source,
                                            const ImageBurnOptions& options, const BurnProgress& progress = {});

}  // namespace dc::cd

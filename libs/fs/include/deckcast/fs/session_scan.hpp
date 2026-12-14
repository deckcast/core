// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Hidden and overwritten sessions of a multisession disc (docs/specs/disc-storage.md, section 6.2). The newest
/// session gives the file system that a computer shows, and the files of the earlier sessions stay on the disc. These
/// functions find the ISO 9660 volume of each session and the files of the earlier sessions that the last session does
/// not show, or shows with other data. They read only.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/recover.hpp>

#include <string>
#include <vector>

namespace dc::fs {

/// The blocks between the end of a session and the start of the next one on a CD: the lead-out (6750), the lead-in
/// (4500) and the pregap (150).
inline constexpr u64 kSessionGap = 11'400;

/// The ISO 9660 volume of one session.
struct SessionVolume {
    int session{0};        ///< The number of the session, from 1, in the order of the volumes on the disc.
    u64 start{0};          ///< The first block of the session: the volume descriptors start 16 blocks after it.
    u64 blocks{0};         ///< The volume space size of the primary volume descriptor.
    std::string label;     ///< The volume label.
    DateTime created;      ///< The creation date of the volume.
    bool from_toc{false};  ///< The start came from the TOC; else the search found it.
};

/// How find_session_volumes() searches.
struct SessionScanOptions {
    /// Also search each block of the source for a primary volume descriptor, for a damaged TOC and for an old session
    /// that a new format wrote over. Without it, the search tries only the starts of the TOC and the start after each
    /// volume plus kSessionGap.
    bool full_scan{false};
};

/// Finds the ISO 9660 volumes of the sessions of a disc. The source gives the 2048-byte user data where block N is
/// sector N, so that the absolute block numbers of each session work. toc_starts are the first blocks of the data
/// sessions from the TOC (the first data track of each session); they can be empty. A start counts when the block
/// 16 blocks after it is a primary volume descriptor and the volume opens. The result is in the order of the starts,
/// and each volume has its session number in that order.
[[nodiscard]] Result<std::vector<SessionVolume>> find_session_volumes(BlockSource& disc,
                                                                      const std::vector<u64>& toc_starts,
                                                                      const SessionScanOptions& options = {});

/// Gives the files of the earlier sessions that the last volume does not have (deleted by a later session) or has
/// with other data (replaced: RecoveredFile::replaced). Each item has the kind earlier_session, its session, its path
/// in that session, and its extents (byte offsets in the source). A file that more sessions keep with the same data
/// is given once, from its newest earlier session. The confidence is high: a write-once disc keeps the old data. The
/// options give the names that the volumes use (Joliet, Rock Ridge).
[[nodiscard]] Result<std::vector<RecoveredFile>> earlier_session_files(BlockSource& disc,
                                                                       const std::vector<SessionVolume>& volumes,
                                                                       const IsoOptions& options = {});

}  // namespace dc::fs

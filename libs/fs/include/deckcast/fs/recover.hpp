// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The results of the forensic scans of docs/specs/disc-storage.md, section 6: deleted files, lost files and files of
/// earlier sessions. The scans are read only. They never write to the source. Each recovered item tells where its data
/// came from, so that a program can show it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// Where a recovered item comes from.
enum class RecoveredKind : u8 {
    deleted,          ///< A deleted record of the file system.
    lost,             ///< A file found by its header in free space, without a record.
    earlier_session,  ///< A file of a session that a later session hides or writes over.
};

/// How sure the scan is that the data is the data of the original file.
enum class Confidence : u8 {
    low,     ///< The data can be from another file: for example, the header does not agree with the extension.
    medium,  ///< The data is probably correct, but the scan guessed a part of its location.
    high,    ///< The data is at the location that the record gives, and nothing else uses it.
};

/// Gives "deleted", "lost" or "earlier session".
[[nodiscard]] const char* to_string(RecoveredKind kind) noexcept;

/// Gives "low", "medium" or "high".
[[nodiscard]] const char* to_string(Confidence confidence) noexcept;

/// A file or a folder that a forensic scan found.
struct RecoveredFile {
    /// The path, such as "/DOCS/REPORT.TXT", with the folders that the scan knows.
    std::string path;
    /// The name, the type, the size and the date. Entry::extents gives the byte ranges of the data in the source, in
    /// the order of the file (Extent::block is a byte offset). For a folder, the ranges of its records. A file
    /// without extents can keep its data in Entry::data, for example an NTFS file whose data is in its MFT record.
    Entry entry;
    RecoveredKind kind{RecoveredKind::deleted};  ///< Where the item comes from.
    Confidence confidence{Confidence::low};      ///< How sure the scan is about the data.
    bool name_guessed{false};                    ///< A part of the name is not known; "_" stands for it.
    int session{0};        ///< For a file of an earlier session: the number of its session, from 1.
    bool replaced{false};  ///< For a file of an earlier session: a later session has a file with this path.
};

/// Reads bytes of a recovered file from a byte offset, through its extents. The read stops at the end of the file;
/// the result is the number of bytes read.
[[nodiscard]] Result<usize> read_recovered(BlockSource& source, const RecoveredFile& file, u64 offset,
                                           std::span<u8> out);

/// Tells if byte ranges of a source hold meaningful data: at least one byte, and not one byte value only. The read
/// stops at the first byte that is not the same as the first byte.
[[nodiscard]] Result<bool> has_meaningful_data(BlockSource& source, const std::vector<Extent>& extents);

/// The settings of find_lost_files().
struct LostFileOptions {
    u32 alignment{512};                 ///< The step of the search: 512 on disks, 2048 on discs.
    u64 max_file_bytes{u64{1} << 30U};  ///< The largest file that the search gives.
    usize max_files{100'000};           ///< The largest number of files that the search gives.
};

/// Searches byte ranges of a source for files by their headers (docs/specs/disc-storage.md, section 6.3). The formats
/// are JPEG, PNG, GIF, BMP, WAV, AVI, WebP, MP3 (with an ID3 tag), MP4 and QuickTime, Ogg, FLAC, PDF, ZIP (with the
/// Office Open XML, OpenDocument, EPUB and JAR kinds) and 7z. The ranges are searched as one stream, in their order:
/// a file can go on from the end of one range to the start of the next, as the free clusters of a volume do. Give
/// the free space of a volume, or one range for a whole source. The search looks for a header at each multiple of
/// the alignment. The end of a file comes from its structure (the chunks, the boxes, the frames, the end of the
/// central directory); the confidence is high then. The end of a FLAC file and of a PDF file is a guess (the next
/// header or a sector of zeros); the confidence is low or medium. Each item has the kind lost and a name such as
/// "lost_00012a00.jpg" from the byte offset of its first byte. The search does not write to the source.
[[nodiscard]] Result<std::vector<RecoveredFile>> find_lost_files(BlockSource& source, const std::vector<Extent>& ranges,
                                                                 const LostFileOptions& options = {});

/// Tells if the first bytes of a file agree with the extension of its name, for example FF D8 FF for ".jpg". Gives
/// nullopt when the extension is not in the table of known headers.
[[nodiscard]] std::optional<bool> header_matches(std::string_view name, std::span<const u8> head);

}  // namespace dc::fs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The plan of an audio CD from a CUE sheet: the layout of the disc, and the audio and the R-W sub-channel as streams
/// for the writer. The audio can be in each format that FFmpeg reads, or in raw BIN files.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/formats/cue.hpp>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// How a burn reads an audio file of a CUE sheet.
enum class BurnFileKind {
    decoded,            ///< A file that FFmpeg decodes (FILE type WAVE, AIFF or MP3, also FLAC and others).
    raw_little_endian,  ///< FILE type BINARY: 16-bit little-endian stereo samples with no header.
    raw_big_endian,     ///< FILE type MOTOROLA: 16-bit big-endian stereo samples with no header.
    /// FILE type BINARY with TRACK type CDG: sectors of 2448 bytes, each 2352 bytes of 16-bit
    /// little-endian stereo samples, then 96 bytes of R-W sub-channel data (four packs of 24 bytes, as
    /// in a .cdg file).
    raw_cdg,
};

/// One part of the audio stream of a disc: audio from a file, or silence.
struct BurnSegment {
    std::filesystem::path file;                ///< The audio file. Empty for silence.
    BurnFileKind kind{BurnFileKind::decoded};  ///< How to read the file.
    s64 first{0};                              ///< The first sample frame in the file.
    s64 frames{0};                             ///< The number of sample frames.
    /// The .cdg file of the audio file (96 bytes of R-W data for each sector of the file), or empty.
    std::filesystem::path cdg;
};

/// A CUE sheet that is ready to write.
struct CueBurnPlan {
    /// The tracks, the catalogue number and the CD-TEXT. rw_subcode is true when a file has CD+G data.
    cd::DiscLayout layout;
    std::vector<BurnSegment> segments;  ///< The audio stream from LBA 0 (index 1 of track 1) to the lead-out.
    std::vector<std::string> notes;     ///< What the plan changed or did not use in the sheet, one sentence each.
};

/// The settings of a plan.
struct CueBurnPlanOptions {
    bool cd_text{true};  ///< Write the TITLE, PERFORMER and SONGWRITER lines as CD-TEXT.
    /// Write the CD+G graphics of a .cdg file next to an audio file (the same name with the extension
    /// .cdg, as a rip writes it) in the R-W sub-channel of the sectors of that file.
    bool cdg_files{true};
};

/// Makes the plan of a parsed CUE sheet. The file names are relative to folder. A TRACK of type CDG
/// must be in a BINARY file with sectors of 2448 bytes (see BurnFileKind::raw_cdg); all tracks of
/// that file must be CDG tracks. With CueBurnPlanOptions::cdg_files, an audio file with a .cdg file
/// next to it gets the R-W data of that file: the first 96 bytes for the first sector of the audio
/// file, and so on. Sectors after the end of the .cdg file get zero R-W data. A file that is not
/// there can have another audio extension (for example .flac for .wav); the notes then name the file
/// that the burn uses. Each file is decoded once for its exact length. A file that does not end on a whole
/// sector gets silence to the end of the sector. A file that is not 44.1 kHz stereo is converted.
///
/// It fails with invalid_argument for a sheet with no track, a track without INDEX 01, indexes that
/// are not in order or outside their file, and a layout that does not follow the Red Book rules (for
/// example a track shorter than 4 seconds). It fails with unsupported for a data track and for audio
/// before INDEX 01 of track 1 (a hidden track). It fails with not_found for a file that is not there,
/// with the decoder error for a file that does not decode, and with conflict when cancel becomes true.
/// The progress gives 0 to 1 as the files are checked.
[[nodiscard]] Result<CueBurnPlan> plan_cue_burn(const formats::CueSheet& sheet, const std::filesystem::path& folder,
                                                const CueBurnPlanOptions& options = {}, const JobControl& control = {});

/// Reads a CUE sheet file and makes its plan, with the file names relative to the folder of the sheet.
[[nodiscard]] Result<CueBurnPlan> read_cue_burn(const std::filesystem::path& cue,
                                                const CueBurnPlanOptions& options = {}, const JobControl& control = {});

/// Gives the audio stream of a plan as a source for the writer: 16-bit little-endian stereo, from LBA 0.
/// Each call gives the next bytes. The source opens one file at a time. It fails with io when a file
/// is shorter than it was when the plan was made, and with conflict when cancel becomes true.
[[nodiscard]] cd::BurnSource burn_stream(const CueBurnPlan& plan, const std::atomic<bool>* cancel = nullptr);

/// Gives the R-W sub-channel of a plan as a source for the writer: 96 bytes for each sector from LBA 0,
/// in the order of the audio stream. Sectors from a CDG file give their R-W data; other sectors give
/// zeros. Use it when plan.layout.rw_subcode is true. It fails like burn_stream().
[[nodiscard]] cd::BurnSource burn_subcode(const CueBurnPlan& plan, const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::disc_jobs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disc of a CD mastering timeline: the Red Book check, the disc layout from the track and index
/// markers, the 16-bit audio stream for cd::write_disc(), and the exports to a DDP 2.00 fileset with a
/// PQ sheet, and to one WAV file with a CUE sheet.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/mastering/mastering.hpp>
#include <deckcast/mastering/timeline.hpp>
#include <deckcast/mastering/timeline_render.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::mastering {

/// How serious a problem of a disc is.
enum class DiscIssueLevel {
    error,    ///< The disc cannot be written or exported.
    warning,  ///< The disc can be written, but the result can be wrong, for example a bad ISRC check.
};

/// A problem of a disc that check_disc() found.
struct DiscIssue {
    DiscIssueLevel level{DiscIssueLevel::error};  ///< How serious it is.
    std::string message;                          ///< What is wrong, for people.
    s64 position{-1};                             ///< The sector on the timeline, or -1.
};

/// Tells if an ISRC has the correct form: 12 characters, the country code (2 letters), the registrant
/// (3 letters or digits), the year (2 digits) and the designation (5 digits). Lower case is accepted.
[[nodiscard]] bool valid_isrc(std::string_view isrc) noexcept;

/// Tells if a catalogue number is 13 digits with a correct EAN-13 check digit.
[[nodiscard]] bool valid_upc(std::string_view upc) noexcept;

/// Checks the Red Book rules of the disc of a timeline:
/// - errors: no track marker, more than 99 tracks or indexes in a track, a track shorter than 4 s,
///   no audio after the last track marker, a bad ISRC or catalogue number form, CD-Text that is
///   longer than the lead-in can hold, an index marker before the first track;
/// - warnings: audio before the first track marker (it is not on the disc), a program longer than the
///   target disc, a catalogue number with a bad check digit, a pause shorter than 2 s before track 2
///   and up is not a problem, so it is not reported.
[[nodiscard]] std::vector<DiscIssue> check_disc(const TimelineState& state);

/// The disc of a timeline.
struct TimelineDisc {
    cd::DiscLayout layout;            ///< The tracks, pregaps, indexes, ISRCs, flags, catalogue number and CD-Text.
    s64 first_sector{0};              ///< The sector of the timeline at LBA 0 (index 1 of track 1).
    s64 sectors{0};                   ///< The sectors of the audio stream, from LBA 0 to the lead-out.
    std::vector<DiscIssue> warnings;  ///< The warnings of check_disc().
};

/// Makes the disc of a timeline. Track n goes from its marker to the start of the pause of track n + 1;
/// the last track ends at the end of the last event. The pause of the first track is not used: a
/// writer adds the 2-second pregap of track 1. It fails with invalid_argument and the first error of
/// check_disc().
[[nodiscard]] Result<TimelineDisc> make_disc(const TimelineState& state);

/// The settings of the 16-bit audio of a disc.
struct DiscOutputOptions {
    /// The mastering chain over the whole program, or none. When set, the program is rendered into memory
    /// (about 750 MB for 74 minutes), mastered with master_track(), and its 16-bit output (dither or HDCD,
    /// from the settings) is used without more dither. dither_bits must be 16.
    std::optional<MasteringSettings> master;
    bool dither{true};  ///< Without master: dither the float mix to 16 bits. False: round.
    dsp::NoiseShaping noise_shaping{dsp::NoiseShaping::lipshitz};  ///< The noise shaping of the dither.
    u64 seed{1};                                                   ///< The seed of the dither noise.
};

/// The audio of a disc for cd::write_disc() or cd::write_ddp(), with its counters.
struct DiscOutput {
    cd::BurnSource source;                     ///< 16-bit little-endian stereo from LBA 0.
    std::shared_ptr<const s64> clipped;        ///< The samples that the 16-bit conversion clipped so far.
    std::optional<MasteringReport> mastering;  ///< The report of the mastering chain, when it ran.
};

/// Makes the audio source of a disc from a render plan of the same timeline. With a mastering chain, it
/// renders and masters the program first (the progress gives 0 to 1 for that part; false cancels with
/// conflict).
[[nodiscard]] Result<DiscOutput> make_disc_output(std::shared_ptr<const RenderPlan> plan, const TimelineDisc& disc,
                                                  const DiscOutputOptions& options = {},
                                                  const std::function<bool(f64)>& progress = {});

/// Makes the CUE sheet of a disc for one audio file: CATALOG, the album text, and for each track the
/// text, ISRC, FLAGS (PRE, DCP), INDEX 00 for a pause and INDEX 01 and up. The file starts at index 1 of
/// track 1: a writer adds the 2-second pregap of track 1.
[[nodiscard]] formats::CueSheet make_disc_cue(const TimelineDisc& disc, const TimelineState& state,
                                              const std::string& audio_file);

/// The settings of the exports.
struct DiscExportOptions {
    DiscOutputOptions audio;  ///< The 16-bit audio.
    std::string master_id;    ///< DDP: the master identifier. Empty: the catalogue number or "DECKCAST".
    bool checksums{true};     ///< DDP: write CHECKSUM.MD5 and CHECKSUM.TXT.
    bool pq_sheet{true};      ///< DDP: write PQSHEET.TXT and PQSHEET.CSV.
    bool check_clips{true};   ///< Fail with conflict before the export when check_clips() finds a clip.
};

/// The result of an export.
struct DiscExportReport {
    TimelineDisc disc;                         ///< The disc.
    s64 clipped{0};                            ///< Samples that the 16-bit conversion clipped.
    std::optional<ClipCheck> clips;            ///< The clip check, when it ran.
    std::optional<MasteringReport> mastering;  ///< The mastering chain, when it ran.
    std::vector<std::filesystem::path> files;  ///< The files that the export wrote.
};

/// Writes the disc of a timeline as a DDP 2.00 fileset into a directory, with the PQ sheets. The
/// progress gives 0 to 1; false cancels with conflict.
[[nodiscard]] Result<DiscExportReport> export_timeline_ddp(const std::filesystem::path& directory,
                                                           const TimelineState& state, const MediaAudio& media,
                                                           const DiscExportOptions& options = {},
                                                           const std::function<bool(f64)>& progress = {});

/// Writes the disc of a timeline as one 16-bit WAV file and a CUE sheet with the same name ("name.wav"
/// and "name.cue") into a directory. The WAV file starts at index 1 of track 1.
[[nodiscard]] Result<DiscExportReport> export_timeline_wav_cue(const std::filesystem::path& directory,
                                                               std::string_view name, const TimelineState& state,
                                                               const MediaAudio& media,
                                                               const DiscExportOptions& options = {},
                                                               const std::function<bool(f64)>& progress = {});

}  // namespace dc::mastering

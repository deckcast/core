// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The rip of an album: a secure rip of each track into a WAV file, with the gap mode, then an encode
/// in the background while the next track rips, the AccurateRip result, a CUE sheet and a rip log.
/// Run it on a worker thread, never on the UI thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/disc_jobs/accuraterip_db.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/ctdb.hpp>
#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>
#include <deckcast/dsp/hdcd.hpp>
#include <deckcast/media/encoder.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The default pattern of the output file names. See dc::media::expand_output_template().
inline constexpr const char* kDefaultNamePattern = "{album_artist}/{album}/{track:2} {title}";

/// The settings of a rip.
struct RipSettings {
    std::filesystem::path output_dir;                       ///< The folder of the output files.
    std::string name_pattern{kDefaultNamePattern};          ///< The pattern of each track file, without extension.
    std::optional<media::Codec> codec{media::Codec::flac};  ///< The encode codec. Nothing keeps the WAV files only.
    int compression_level{-1};                              ///< The codec effort. -1 gives the default.
    s64 bit_rate{0};                                        ///< Bits per second for lossy codecs. 0 gives the default.
    bool keep_wav{false};                                   ///< Keep the WAV files after a good encode.
    GapMode gap_mode{GapMode::append_to_previous};          ///< What to do with the pregaps.
    cd::RipOptions rip;                                     ///< The secure rip settings and the read offset.
    std::vector<int> tracks;                                ///< The track numbers to rip. Empty rips all audio tracks.
    bool write_cue{true};                                   ///< Write a CUE sheet (only for a rip of all tracks).
    bool write_log{true};                                   ///< Write the rip log.
    bool write_cdg{true};                                   ///< Write a .cdg file for each track of a CD+G disc.
    bool overwrite{false};                                  ///< Replace files that exist.
    usize encode_threads{0};                                ///< The encode threads. 0 uses the hardware threads.
    std::string program{"DeckCast"};                        ///< The program name in the CUE sheet and the log.
    std::string date;                                       ///< The date of the log. Empty uses the time now (UTC).
    /// Gets the first npar rows of the CTDB repair data of an entry (see fetch_ctdb_parity()). When it
    /// is set and a CTDB entry matches the rip with errors, the rip repairs the files before the encode.
    std::function<Result<std::vector<u8>>(const cd::CtdbEntry& entry, int npar)> ctdb_parity;
    /// Make a CTDB submission of the rip (RipReport::ctdb_submission). Set it only when the user agrees.
    bool ctdb_submit{false};
    std::string ctdb_user_id;  ///< The CTDB identifier of the installation. Do not use personal data.
    /// Also write a decoded 24-bit file of each track with HDCD, in the folder "HDCD 24-bit" next to
    /// the track file: a 24-bit FLAC file when there is a codec, or a 24-bit WAV file when there is
    /// none. The track file does not change.
    bool hdcd_decode{false};
    /// Read each track two times and compare the CRCs: a test read that writes no file, then the copy.
    bool test_and_copy{false};
};

/// The test read of a track (RipSettings::test_and_copy) against its copy.
struct TestRead {
    u32 test_crc{0};  ///< The CRC-32 of the TOC range of the track in the test read.
    u32 copy_crc{0};  ///< The CRC-32 of the same range in the copy, before a CTDB repair.

    /// Tells if both reads gave the same audio.
    [[nodiscard]] bool matches() const noexcept { return test_crc == copy_crc; }
};

/// The result of one track.
struct TrackResult {
    int number{0};                                 ///< The track number.
    TrackFile plan;                                ///< The sectors of the file.
    cd::TrackRip rip;                              ///< The secure rip of the TOC range of the track.
    u32 file_crc32{0};                             ///< The CRC-32 of the audio in the file.
    u32 file_crc32_skip_zero{0};                   ///< The CRC-32 of the file without the zero samples.
    std::optional<cd::AccurateRipMatch> accurate;  ///< The AccurateRip result, when the database has the disc.
    std::optional<cd::CtdbTrackMatch>
        ctdb;                      ///< The CTDB result, when the database has the disc and all tracks were ripped.
    std::filesystem::path wav;     ///< The WAV file.
    std::filesystem::path output;  ///< The encoded file, or the WAV file when there is no codec.
    bool encoded{false};           ///< True when the encode is done (or there is no codec).
    std::string encode_error;      ///< Why the encode failed, or empty.
    /// What the HDCD decoder found in the file, when it found HDCD. The file keeps the audio of the
    /// disc; an encoded file gets the tag "HDCD" with the value "Yes".
    std::optional<dsp::HdcdReport> hdcd;
    std::filesystem::path hdcd_output;  ///< The decoded 24-bit file (RipSettings::hdcd_decode), or empty.
    std::string hdcd_error;             ///< Why the decoded file failed, or empty.
    std::optional<TestRead> test;       ///< The test read, when RipSettings::test_and_copy is set.

    /// Tells if each sector had enough equal reads.
    [[nodiscard]] bool secure() const noexcept { return rip.suspicious.empty(); }
};

/// The CTDB repair of a rip.
struct CtdbRepairReport {
    s64 entry_id{0};           ///< The entry that matches the rip with errors.
    int confidence{0};         ///< The confidence of the entry.
    s32 shift{0};              ///< The shift of the entry in samples.
    int npar{0};               ///< The rows of repair data that were used, or 0.
    bool repaired{false};      ///< True when the files were repaired and have the checksum of the entry.
    usize words{0};            ///< The number of repaired 16-bit words.
    std::vector<s32> sectors;  ///< The repaired sectors (LBA), in order.
    std::string error;         ///< Why there was no repair, or empty.
};

/// The result of a rip.
struct RipReport {
    std::vector<TrackResult> tracks;  ///< The ripped tracks, in order.
    std::filesystem::path cue;        ///< The CUE sheet, or empty.
    std::filesystem::path log;        ///< The rip log, or empty.
    std::string log_text;             ///< The text of the rip log.
    bool ctdb_found{false};           ///< True when the CTDB database has the disc.
    std::optional<CdgReport> cdg;     ///< The .cdg files, when the program wrote them (see rip_cdg_files()).
    std::string cdg_error;            ///< Why the .cdg files failed, or empty.
    std::filesystem::path cover;  ///< The cover file in the folder of the rip, or empty when the album has no cover.
    std::string cover_error;      ///< Why the cover could not go into a file, or empty.
    /// The CTDB repair, when an entry matched the rip with errors and RipSettings::ctdb_parity is set.
    std::optional<CtdbRepairReport> ctdb_repair;
    /// The CTDB submission with all 16 rows of repair data, for submit_ctdb(). Only when
    /// RipSettings::ctdb_submit is true and the rip can go to CTDB (see RipJob).
    std::optional<cd::CtdbSubmission> ctdb_submission;
    std::string ctdb_submit_note;  ///< Why there is no submission, or empty.

    /// Tells if all tracks are secure, encoded, the same as their test read (when there is one) and, when a
    /// database has the disc, accurate in it, and the .cdg files (when there are any) have all graphics.
    [[nodiscard]] bool ok() const noexcept;
};

/// What happens during a rip. All functions are optional. They run on the thread of the job, or
/// on an encode thread (on_encode). They must return quickly.
struct RipEvents {
    /// The progress of the test read of a track, 0 to 1 (RipSettings::test_and_copy). The rip of the track follows.
    std::function<void(int track, f64 progress)> on_test_progress;
    /// The rip progress of a track, 0 to 1.
    std::function<void(int track, f64 progress)> on_rip_progress;
    /// A track is ripped and its encode is queued.
    std::function<void(const TrackResult& track)> on_track_ripped;
    /// The encode progress of a track, 0 to 1, and its end (done true, error empty when it succeeded).
    std::function<void(int track, f64 progress, bool done, const std::string& error)> on_encode;
    /// The progress of the .cdg file of a track, 0 to 1 (see rip_cdg_files()).
    std::function<void(int track, f64 progress)> on_cdg_progress;
};

/// The answers of the online databases for the disc of a rip. A database that was not asked has no value.
struct RipDatabases {
    std::optional<AccurateRipData> accuraterip;  ///< The AccurateRip data (see fetch_accuraterip()).
    std::optional<cd::CtdbData> ctdb;            ///< The CTDB lookup answer (see fetch_ctdb()).
};

/// The rip of an album: for each track, a secure rip of its TOC range with the reader, the audio sent to
/// the WAV files of the gap plan, and an encode job. The AccurateRip result uses the TOC range of
/// each track, so it does not change with the gap mode. The CRC of the file covers the audio in the
/// file. When the caller cancels the job, the rip stops at the next block and fails with conflict; the
/// files of the track that was ripping are removed. A read that fails fails the rip with its error.
/// A track with suspicious sectors is kept, and the report and the log name the sectors.
/// When the album has a cover, the rip puts it into each encoded file and writes it into the folder
/// as "cover.jpg" or "cover.png". A cover that fails does not fail the rip: cover_error tells why.
/// When ctdb has the disc and the rip has all audio tracks, each track is also checked against the
/// CTDB track checksums, with the search for a different offset (see cd::CtdbAccumulator).
///
/// Test and copy: with settings.test_and_copy, each track of the rip is read one time before its copy, also
/// securely, and TrackResult::test keeps both CRCs. The CRCs are for the TOC range of the track, so they do not
/// change with the gap mode. The cache of the drive is defeated between the two reads. A difference does not
/// stop the rip: RipReport::ok() is false, and the log names the track.
///
/// CTDB repair: when settings.ctdb_parity is set, the rip has all audio tracks and an entry of ctdb
/// matches the rip with errors, the encodes wait until all tracks are ripped. The rip gets 4, then
/// 8, then 16 rows of the repair data of the entry. When the repair gives the checksum of the entry,
/// it changes the words in the WAV files and calculates the CRCs, the AccurateRip result and the
/// CTDB result again. Then the encodes start. The report and the log give the repaired sectors.
///
/// CTDB submission: when settings.ctdb_submit is true, ctdb has the lookup answer and the rip has
/// all audio tracks, all secure, the same as their test reads and not repaired, the report gets a submission for
/// submit_ctdb(). A rip that matches an entry with no errors confirms that entry. A rip that matches no entry is a new
/// entry only when AccurateRip has the disc and all tracks are accurate in it.
///
/// HDCD: the rip looks for HDCD codes in the audio of each file (after a CTDB repair, in the repaired
/// audio). The files keep the audio of the disc. TrackResult::hdcd and the log give what was found,
/// and an encoded file gets the tag "HDCD". With settings.hdcd_decode, each track with HDCD also gets
/// a decoded 24-bit file (see RipSettings::hdcd_decode).
///
/// Progress: the steps are "Testing track N", "Ripping track N" and "Encoding". RipEvents gives the progress of each
/// track and of each encode.
class RipJob final : public Job<RipReport> {
public:
    /// Makes the job.
    /// @param reader     Reads the audio of the disc. It must live until run() returns.
    /// @param disc       The disc (see read_disc()).
    /// @param album      The album data, for the file names, the tags and the CUE sheet.
    /// @param settings   The settings.
    /// @param databases  The answers of the online databases.
    /// @param events     The events of the tracks.
    RipJob(cd::DiscReader& reader, DiscInfo disc, AlbumMetadata album, RipSettings settings,
           RipDatabases databases = {}, RipEvents events = {});

protected:
    /// Rips the album. The track files get their names one by one, so a rip that stops keeps the complete tracks.
    [[nodiscard]] Result<RipReport> execute(const JobControl& control) override;

private:
    class Run;

    cd::DiscReader& reader_;
    DiscInfo disc_;
    AlbumMetadata album_;
    RipSettings settings_;
    RipDatabases databases_;
    RipEvents events_;
};

/// Runs a RipJob with only a cancel flag, for a caller that uses RipEvents for the progress.
[[nodiscard]] Result<RipReport> rip_album(cd::DiscReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                                          const RipSettings& settings,
                                          const std::optional<AccurateRipData>& accuraterip,
                                          const RipEvents& events = {}, const std::atomic<bool>* cancel = nullptr,
                                          const std::optional<cd::CtdbData>& ctdb = std::nullopt);

/// Gives the result of a CTDB repair in one line, for example "100 words in 2 sectors repaired".
[[nodiscard]] std::string ctdb_repair_summary(const CtdbRepairReport& repair);

/// Writes the .cdg file of each track of a rip of a CD+G disc, next to the audio file (see
/// rip_cdg()). It fails with invalid_argument when the disc has no CD+G format or the rip has no
/// track. The progress gives the track number and 0 to 1.
[[nodiscard]] Result<CdgReport> rip_cdg_files(cd::DiscReader& reader, const DiscInfo& disc, const RipReport& rip,
                                              const RipSettings& settings,
                                              const std::function<void(int track, f64 progress)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Gives the BIN file of an image rip: the folder of the name pattern (for example
/// "{album_artist}/{album}") in the output folder, and the album title as the name. A disc with no
/// album title gets the kind of the disc and a number from its TOC, for example "CD-i 1A2B3C4D".
[[nodiscard]] Result<std::filesystem::path> image_path(const RipSettings& settings, const AlbumMetadata& album,
                                                       const DiscInfo& disc);

}  // namespace dc::disc_jobs

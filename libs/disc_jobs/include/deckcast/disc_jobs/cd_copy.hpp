// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Copy CD: read an audio CD securely to an image in the temporary folder (a BIN file of raw audio and
/// a CUE sheet with the layout), then write each copy from the image, with one drive or with two
/// drives. The layout comes from the TOC and the Q sub-channel (pregaps, index marks, ISRCs, the
/// catalogue number and the flags) and the CD-TEXT of the disc. A copy is never written from encoded
/// files. Run it on a worker thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/copy.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/disc_jobs/burn_job.hpp>
#include <deckcast/disc_jobs/disc_verify.hpp>
#include <deckcast/formats/cue.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// The disc to copy: its TOC, its Q sub-channel, a reader of its audio, a reader of its R-W
/// sub-channel, and its CD-TEXT.
struct CopySource {
    cd::Toc toc;                        ///< The TOC of the disc.
    cd::QSource q;                      ///< Reads the Q sub-channel of a sector.
    cd::DiscReader* reader{nullptr};    ///< Reads the audio. It must live until the read ends.
    cd::DiscReader* raw{nullptr};       ///< Reads the R-W data (CD+G). nullptr: the copy has no R-W data.
    std::optional<cd::CdText> cd_text;  ///< The CD-TEXT of the disc, if it has one.
};

/// The settings of a copy.
struct CopySettings : BurnSettings {
    std::filesystem::path temp_dir;  ///< The folder of the image. It must have space for the whole disc.
    cd::RipOptions rip;              ///< The secure read: the read offset of the source drive, the reads.
    /// The layout scan: ISRCs, catalogue number, and index marks (on by default for a copy).
    cd::ScanOptions scan{[] {
        cd::ScanOptions options;
        options.find_indexes = true;
        return options;
    }()};
    bool cd_text{true};          ///< Copy the CD-TEXT of the disc.
    bool cdg{true};              ///< Copy the R-W data of a CD+G, CD+EG or CD+MIDI disc.
    int write_offset{0};         ///< The write offset of the target drive, in samples.
    bool keep_image{false};      ///< Keep the image files after the last copy.
    VerifySettings verify_with;  ///< The settings of the verification: the read offset of the target drive.
};

/// The image of a disc in the temporary folder.
struct CopyImage {
    cd::DiscLayout layout;        ///< The layout to write.
    cd::DiscRip rip;              ///< The result of the secure read of each track.
    std::filesystem::path bin;    ///< The raw audio from LBA 0: 16-bit little-endian stereo.
    std::filesystem::path cue;    ///< A CUE sheet of the BIN file, which the burn command can also write.
    std::filesystem::path cdg;    ///< The R-W data from LBA 0 (96 bytes for each sector), or empty.
    formats::CueSheet cue_sheet;  ///< The parsed CUE sheet.
};

/// The result of a copy.
struct CopyReport : BurnCounts {
    CopyImage image;                   ///< The image and the read.
    bool kept{false};                  ///< True when the image files are still in the temporary folder.
    std::vector<DiscVerify> verified;  ///< With BurnSettings::verify, the verification of each copy, in order.
};

/// Fails with conflict when a folder has less free space than bytes, with a message that gives both
/// sizes. A folder that does not exist fails with not_found.
[[nodiscard]] Result<void> check_temp_space(const std::filesystem::path& folder, u64 bytes);

/// Makes the CUE sheet of a layout with one BINARY file: the index marks, the ISRCs, the flags, the
/// catalogue number, and the titles and performers of the first CD-TEXT block.
[[nodiscard]] formats::CueSheet copy_cue_sheet(const cd::DiscLayout& layout, const std::string& bin_name);

/// Reads a disc to an image: the layout scan, the CD-TEXT, a check of the free space, and the secure
/// read of the whole audio stream into "copy.bin" with "copy.cue" in the temporary folder. A file
/// that exists is replaced. When the source has a raw reader, CopySettings::cdg is set, and the disc
/// has CD+G or CD+EG graphics, the R-W data of the whole disc goes into "copy.cdg" and the layout
/// gets rw_subcode. The burn command also writes "copy.cdg" with "copy.cue". The progress gives 0 to 1. It fails with
/// the error of a step, with conflict when the folder is too small or after a cancel, and with io for a file
/// error. A read with suspicious sectors does not fail: see CopyImage::rip.
[[nodiscard]] Result<CopyImage> read_copy_image(const CopySource& source, const CopySettings& settings,
                                                const JobControl& control = {});

/// Reads the audio CD in a drive to an image: the TOC, the Q sub-channel, the CD-TEXT (with
/// CopySettings::cd_text), the audio and the R-W data (with CopySettings::cdg). See read_copy_image().
[[nodiscard]] Result<CopyImage> read_drive_image(cd::Drive& drive, const CopySettings& settings,
                                                 const JobControl& control = {});

/// Removes the BIN file, the CUE sheet and the R-W data of an image. A file that is not there is not an error.
void remove_copy_image(const CopyImage& image) noexcept;

/// Writes the copies of an image that read_copy_image() made, at once (DAO), with the R-W data when the image has it.
/// It fails like dc::cd::write_disc() and with conflict after a cancel. The image files stay.
class CopyWriteJob final : public BurnJob<CopySettings, CopyReport> {
public:
    /// Makes the job.
    /// @param target     The drive that writes. It must live longer than the job.
    /// @param image      The image.
    /// @param settings   The settings of the copy.
    /// @param ask_first  Ask for the first disc too. Use it for one drive, because the original is in it.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy in a second drive.
    CopyWriteJob(cd::Drive& target, CopyImage image, CopySettings settings, bool ask_first, NextDisc next_disc = {})
        : BurnJob(target, std::move(settings), std::move(next_disc)), image_(std::move(image)), ask_first_(ask_first) {}

protected:
    /// Checks the write offset and puts the image in the report.
    /// @param control  Not used: this step is short.
    [[nodiscard]] Result<void> prepare(const JobControl& control) override;
    /// Writes one disc from the image files.
    /// @param control   The cancel flag.
    /// @param on_write  Takes the progress of the write.
    [[nodiscard]] Result<void> write_copy(const JobControl& control, const cd::BurnProgress& on_write) override;
    /// Compares the disc with the BIN file.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<void> verify_copy(const JobControl& control) override;
    /// Tells if the original is in the drive that writes.
    [[nodiscard]] bool ask_first() const noexcept override { return ask_first_; }
    /// Gives the error text of a cancelled copy.
    [[nodiscard]] std::string_view cancel_text() const noexcept override { return "The copy was cancelled"; }

private:
    CopyImage image_;
    bool ask_first_;
};

/// Copies an audio CD: reads it to an image, then writes the copies. With no target drive, the same drive writes: the
/// job opens the tray and asks for a blank disc. The image files are removed at the end, unless keep_image is set.
/// The read gets the first half of the progress. It fails like read_drive_image() and CopyWriteJob.
class CdCopyJob final : public Job<CopyReport> {
public:
    /// Makes the job. The drives must live longer than the job.
    /// @param source     The drive with the disc.
    /// @param target     The drive that writes. Null: the source drive writes.
    /// @param settings   The settings of the copy.
    /// @param next_disc  Asks for each blank disc.
    CdCopyJob(cd::Drive& source, cd::Drive* target, CopySettings settings, NextDisc next_disc = {})
        : source_(source), target_(target), settings_(std::move(settings)), next_disc_(std::move(next_disc)) {}

protected:
    /// Reads the disc and writes the copies.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<CopyReport> execute(const JobControl& control) override;

private:
    cd::Drive& source_;
    cd::Drive* target_;
    CopySettings settings_;
    NextDisc next_disc_;
};

}  // namespace dc::disc_jobs

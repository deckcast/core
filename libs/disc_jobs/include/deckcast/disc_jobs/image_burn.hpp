// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Write any disc image to a CD: CloneCD, Alcohol 120%, Nero, DiscJuggler, Apple DMG, and CUE sheets
/// with data tracks. The image opens as a dc::fs::DiscImage. Its sessions and tracks become the
/// layout of the session-at-once writer (dc::cd::write_image_disc()), and its raw sectors are the data. Run it on a
/// worker thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/image_burn.hpp>
#include <deckcast/disc_jobs/burn_job.hpp>
#include <deckcast/disc_jobs/data_verify.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// The job that writes a file.
enum class BurnRoute : u8 {
    audio_cue,  ///< A CUE sheet with audio tracks only: CueBurnJob (CD-TEXT, CD+G, write offset).
    data,       ///< A file of 2048-byte sectors (.iso, .udf): DataBurnJob (CD, DVD and BD).
    image,      ///< Another disc image, or a CUE sheet with a data track: ImageBurnJob (CD only).
};

/// Gives the route of a file: .iso and .udf go to data, a CUE sheet with a data track or with more than
/// one session goes to image, a CUE sheet with audio only goes to audio_cue, and each other container
/// that dc_fs opens (CloneCD, Alcohol 120%, Nero, DiscJuggler, Toast, CDR, DMG) goes to image. It fails
/// with invalid_argument for a file that is not a known image, and with the errors of the reader.
[[nodiscard]] Result<BurnRoute> burn_route(const std::filesystem::path& file);

/// Makes the layout of the writer from the layout of an image. A Mode 2 track is CD-ROM XA (data form 21h)
/// in a session with the disc type 10h or 20h, and formless Mode 2 (31h) in other sessions. notes gets
/// one sentence for each part of the image that the writer does not write (CD-TEXT, the R-W sub-channel).
[[nodiscard]] cd::RawDiscLayout raw_layout_of(const fs::DiscLayout& layout, bool has_subchannel,
                                              std::vector<std::string>& notes);

/// A disc image that is ready to write: its container, its layout and the notes of raw_layout_of().
struct ImageBurnInfo {
    std::filesystem::path file;      ///< The image file.
    std::string format;              ///< The container, for example "CloneCD".
    fs::DiscLayout layout;           ///< The sessions and tracks of the image.
    std::vector<std::string> notes;  ///< What the write leaves out, one sentence each.
};

/// Opens a disc image and checks that the writer can write its layout. It fails with the errors of the
/// image and with invalid_argument for a layout that the writer refuses (see dc::cd::validate_raw_layout()).
[[nodiscard]] Result<ImageBurnInfo> read_burn_image(const std::filesystem::path& file);

/// Gives the name of the mode of a track for a table, for example "Mode 1" or "Mode 2 (XA)".
[[nodiscard]] std::string burn_track_mode(const fs::ImageTrack& track, const fs::DiscLayout& layout);

/// The settings of an image burn. BurnSettings::verify reads the data tracks of each disc.
struct ImageBurnSettings : BurnSettings {
    bool keep_open{false};  ///< Leave the disc open after the last session, so that a new session can follow.
};

/// The result of an image burn.
struct ImageBurnReport : BurnCounts {
    std::string format;                ///< The container, for example "CloneCD".
    int sessions{0};                   ///< The sessions on each disc.
    int tracks{0};                     ///< The tracks on each disc.
    s32 sectors{0};                    ///< The sectors from LBA 0 to the lead-out of the last session.
    std::vector<std::string> notes;    ///< What the write leaves out, one sentence each.
    std::vector<DataVerify> verified;  ///< With BurnSettings::verify, the verification of each disc, in order.
};

/// Reads the data tracks (Mode 1 and Mode 2 Form 1) of the disc in the drive with READ (10) and compares the 2048
/// bytes of user data of each sector with the image. Mode 2 Form 2 sectors and audio tracks are not compared. The
/// progress gives 0 to 1. It fails with the errors of the image, and with conflict after a cancel. A sector that the
/// drive cannot read is not a failure: see DataVerifier.
[[nodiscard]] Result<DataVerify> verify_image_disc(cd::Drive& drive, fs::DiscImage& image,
                                                   const JobControl& control = {});

/// Opens a disc image and writes it to a blank CD once for each copy, with all its sessions and tracks. It fails with
/// invalid_argument for a bad setting, with the errors of the image and of dc::cd::write_image_disc(), and with
/// conflict after a cancel.
class ImageBurnJob final : public BurnJob<ImageBurnSettings, ImageBurnReport> {
public:
    /// Makes the job.
    /// @param drive      The drive that writes. It must live longer than the job.
    /// @param file       The image file.
    /// @param settings   The settings of the write.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy.
    ImageBurnJob(cd::Drive& drive, std::filesystem::path file, ImageBurnSettings settings, NextDisc next_disc = {})
        : BurnJob(drive, std::move(settings), std::move(next_disc)), file_(std::move(file)) {}

protected:
    /// Opens the image and checks its layout.
    /// @param control  Not used: this step is short.
    [[nodiscard]] Result<void> prepare(const JobControl& control) override;
    /// Writes one disc from the image.
    /// @param control   The cancel flag.
    /// @param on_write  Takes the progress of the write.
    [[nodiscard]] Result<void> write_copy(const JobControl& control, const cd::BurnProgress& on_write) override;
    /// Compares the data tracks of the disc with the image.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<void> verify_copy(const JobControl& control) override;

private:
    std::filesystem::path file_;
    std::unique_ptr<fs::DiscImage> image_;
    cd::RawDiscLayout layout_;
};

/// Gives one line for an image burn, for example "Wrote 1 of 1 disc(s): CloneCD, 2 sessions, 3 tracks, 74:12.30".
[[nodiscard]] std::string describe_image_burn(const ImageBurnReport& report, int asked, bool test_write);

}  // namespace dc::disc_jobs

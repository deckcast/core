// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Burn a data image (an ISO file of 2048-byte sectors) to a CD, DVD or BD, once or more.
/// dc::cd::write_data_disc() selects the write steps from the media in the drive. Run the job on a worker thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/disc_jobs/burn_job.hpp>
#include <deckcast/disc_jobs/data_verify.hpp>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace dc::disc_jobs {

/// A data image file to burn.
struct DataImage {
    std::filesystem::path file;  ///< The image file.
    s64 sectors{0};              ///< The sectors of 2048 bytes in the file.
    bool iso9660{false};         ///< The file has an ISO 9660 volume.
    std::string label;           ///< The volume label of the ISO 9660 volume, or empty.
    s32 dvd_layer_break{0};      ///< The layer break of a two-layer DVD-Video image (dvd_video_layer_break()), or 0.
};

/// Opens a data image: the size must be a whole number of 2048-byte sectors. The ISO 9660 volume
/// label is read when the file has one; a file without it is burned as it is. It fails with
/// not_found for a file that is not there, and with invalid_argument for an empty file or a size that
/// is not a whole number of sectors.
[[nodiscard]] Result<DataImage> read_data_image(const std::filesystem::path& file);

/// Tells if a file name has an extension of a data image (.iso or .udf, in any case).
[[nodiscard]] bool is_data_image_name(const std::filesystem::path& file);

/// The layer break of DataBurnSettings that puts half of the data on each layer of a DVD-R DL or DVD+R DL.
inline constexpr s32 kBalancedLayerBreak = -1;

/// The settings of a data burn. BurnSettings::test_write works for a CD and a DVD-R only.
struct DataBurnSettings : BurnSettings {
    cd::DataWriteMode mode{cd::DataWriteMode::automatic};  ///< The write type.
    bool keep_appendable{false};                           ///< Close the session but not the disc.
    /// DVD-R DL and DVD+R DL: the sectors on layer 0 (a multiple of 16). 0 keeps the value of the drive, and
    /// kBalancedLayerBreak puts half of the data on each layer (only when the disc takes a layer break and
    /// the data does not fit on layer 0). A DVD-Video image gets its own break on a VOBU of a title in place of
    /// the half (DataImage::dvd_layer_break).
    s32 layer_break{0};
};

/// Sets the write of a disc for MP3 players: one closed session, so that the disc is finalized. On a CD the write is
/// track at once with one Mode 1 data track; DVD media use their own type. Other settings stay the same.
void apply_mp3_disc_preset(DataBurnSettings& settings);

/// Reads sectors sectors from the LBA start of the disc in the drive and compares them with the image file. The
/// progress gives 0 to 1. It fails with io for a read error of the file, and with conflict after a cancel. A sector
/// that the drive cannot read is not a failure: see DataVerifier.
[[nodiscard]] Result<DataVerify> verify_data_disc(cd::Drive& drive, const std::filesystem::path& file, s32 start,
                                                  s64 sectors, const JobControl& control = {});

/// The result of a data burn.
struct DataBurnResult : BurnCounts {
    DataImage image;                        ///< The image.
    std::vector<cd::DataBurnReport> discs;  ///< The result of each disc, in order.
    std::vector<DataVerify> verified;       ///< With BurnSettings::verify, the verification of each disc.
};

/// Writes a data image file to one or more discs. It fails like dc::cd::write_data_disc(), with the errors of
/// read_data_image(), with io for a read error of the file, and with conflict after a cancel.
class DataBurnJob final : public BurnJob<DataBurnSettings, DataBurnResult> {
public:
    /// Makes the job.
    /// @param drive      The drive that writes. It must live longer than the job.
    /// @param file       The image file.
    /// @param settings   The settings of the write.
    /// @param next_disc  Asks for each next disc. Can be empty for one copy.
    DataBurnJob(cd::Drive& drive, std::filesystem::path file, DataBurnSettings settings, NextDisc next_disc = {})
        : BurnJob(drive, std::move(settings), std::move(next_disc)), file_(std::move(file)) {}

protected:
    /// Reads the facts of the image.
    /// @param control  Not used: this step is short.
    [[nodiscard]] Result<void> prepare(const JobControl& control) override;
    /// Writes one disc from the file.
    /// @param control   The cancel flag.
    /// @param on_write  Takes the progress of the write.
    [[nodiscard]] Result<void> write_copy(const JobControl& control, const cd::BurnProgress& on_write) override;
    /// Compares the disc with the file.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<void> verify_copy(const JobControl& control) override;

private:
    /// Gives the layer break for the disc in the drive.
    [[nodiscard]] s32 layer_break_for_disc();

    std::filesystem::path file_;
};

/// Gives one line for a written disc, for example "DVD+R: 1.2 GB at LBA 0, finalized".
[[nodiscard]] std::string describe_data_disc(const cd::DataBurnReport& disc, bool test_write);

}  // namespace dc::disc_jobs

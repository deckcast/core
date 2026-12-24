// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A data disc image (.iso or .udf) from files and folders. The job collects the files with their
/// dates, and dc::fs::IsoBuilder writes ISO 9660, Joliet and UDF over the same file data.
/// Run the build on a worker thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/iso_session.hpp>
#include <deckcast/fs/volume_header.hpp>
#include <deckcast/fs_jobs/mp3_disc.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs_jobs {

/// The file systems of a data image.
enum class FileSystems {
    iso9660,             ///< ISO 9660 alone.
    iso9660_joliet,      ///< ISO 9660 and Joliet.
    iso9660_joliet_udf,  ///< ISO 9660, Joliet and UDF.
    iso9660_udf,         ///< ISO 9660 and UDF: the default.
    udf,                 ///< UDF alone.
};

/// Gives the name of a set of file systems, as the command line takes it: "iso", "iso+joliet",
/// "iso+joliet+udf", "iso+udf" or "udf".
[[nodiscard]] std::string_view file_systems_name(FileSystems systems) noexcept;

/// Reads the name of a set of file systems. It fails with invalid_argument for another name.
[[nodiscard]] Result<FileSystems> parse_file_systems(std::string_view name);

/// Reads a UDF revision: "1.02", "1.50", "2.00", "2.01", "2.50" or "2.60". It fails with
/// invalid_argument for another text.
[[nodiscard]] Result<fs::UdfRevision> parse_udf_revision(std::string_view text);

/// One boot image of a bootable data image.
struct BootImage {
    std::filesystem::path file;                            ///< The boot image file.
    fs::BootPlatform platform{fs::BootPlatform::x86};      ///< The platform: BIOS (x86) or UEFI (efi).
    fs::BootEmulation emulation{fs::BootEmulation::none};  ///< The emulation.
    u16 load_segment{0};                                   ///< The load segment. 0 is the default, 0x07C0.
    u16 sectors{0};          ///< The 512-byte sectors to load. 0: 4 for BIOS, the whole image for UEFI.
    std::string id;          ///< The developer ID, up to 24 characters.
    bool info_table{false};  ///< Write the boot information table into the image, as ISOLINUX needs.
};

/// Reads a boot emulation: "none", "1.2", "1.44", "2.88" or "hd". It fails with invalid_argument for
/// another text.
[[nodiscard]] Result<fs::BootEmulation> parse_boot_emulation(std::string_view text);

/// The fields of the volume header that the user can change. An empty text or a date that is not set keeps the
/// default: the preparer and the application are the program, the creation, modification and effective dates are
/// now, and the volume does not expire.
struct HeaderFields {
    std::string system;              ///< The system identifier.
    std::string volume_set;          ///< The volume set identifier.
    std::string publisher;           ///< The publisher.
    std::string preparer;            ///< The data preparer.
    std::string application;         ///< The application.
    std::string copyright_file;      ///< The name of the copyright file in the root folder.
    std::string abstract_file;       ///< The name of the abstract file in the root folder.
    std::string bibliographic_file;  ///< The name of the bibliographic file in the root folder.
    fs::DateTime created;            ///< The creation date.
    fs::DateTime modified;           ///< The modification date.
    fs::DateTime expires;            ///< The expiration date.
    fs::DateTime effective;          ///< The effective date.

    /// Compares all fields.
    friend bool operator==(const HeaderFields&, const HeaderFields&) = default;
};

/// Reads a date of the volume header: "YYYY-MM-DD", "YYYY-MM-DD HH:MM" or "YYYY-MM-DD HH:MM:SS", in the local time
/// zone. An empty text gives a date that is not set. It fails with invalid_argument for another text, or for a
/// year before 1900 or after 2155.
[[nodiscard]] Result<fs::DateTime> parse_header_date(std::string_view text);

/// Writes a date of the volume header as "YYYY-MM-DD HH:MM:SS". A date that is not set gives an empty text.
[[nodiscard]] std::string header_date_text(const fs::DateTime& date);

/// The settings of a data image.
struct DataBuildSettings {
    /// The files and folders, in order. One folder alone gives its contents to the root folder of
    /// the image. Else each file and folder goes into the root folder with its name.
    std::vector<std::filesystem::path> sources;
    std::filesystem::path output;     ///< The image file. A folder that exists gets the file of the label and ".iso"
                                      ///< (".udf" for UDF alone).
    std::string label;                ///< The volume label. Empty: the name of the one folder, else
                                      ///< "DATA".
    std::string program{"DeckCast"};  ///< The preparer and the application of the volume header.
    FileSystems systems{FileSystems::iso9660_udf};  ///< The file systems.
    fs::UdfRevision udf{fs::UdfRevision::r1_02};    ///< The UDF revision.
    s32 iso_level{1};                               ///< The ISO 9660 level: 1 (8.3 names), 2 or 3 (files of 4
                                                    ///< GiB and more).
    bool overwrite{false};                          ///< Replace the image file when it exists.
    HeaderFields header;                            ///< The fields of the volume header other than the label.
    std::vector<BootImage> boot;  ///< The boot images, at most 8. The first is the default entry. Needs ISO 9660.
    bool hybrid{false};  ///< Write a hybrid partition table, so that the image also boots from a USB drive. Needs a
                         ///< UEFI boot image or hybrid_code.
    std::filesystem::path hybrid_code;  ///< The BIOS boot code of a hybrid image, such as isohdpfx.bin of SYSLINUX
                                        ///< (432 to 512 bytes). Needs a BIOS boot image. Sets hybrid.
    fs::IsoVolume* previous{nullptr};   ///< For a new session of a multisession disc: the volume of the last
                                        ///< session. Its files and folders go into the image after the sources, and
                                        ///< a source with the same path replaces the old file. Needs ISO 9660 without
                                        ///< UDF and without a hybrid partition table. An empty label keeps its label.
    u64 session_start{0};               ///< The first block of the new session on the disc, with previous.
    /// Put the play number in front of each file name, such as "01 - Song.mp3" (numbered_name()). The files of a
    /// folder get numbers in natural name order (natural_less()). The files of the root folder from more than one
    /// source keep the order of the sources. Folder names do not change.
    bool number_files{false};
    /// Check the image for MP3 players (check_mp3_disc()): the report then gives mp3.
    bool check_mp3{false};
};

/// Sets the settings of a data disc for MP3 players (CD players, car stereos): ISO 9660 level 1 and Joliet without
/// UDF, numbered files and the MP3 check. Boot images and the hybrid table are removed. The file data is copied
/// byte for byte, so the ID3 tags of each file stay the same. Burn the image in one closed session with
/// apply_mp3_disc_preset(DataBurnSettings&) of dc_disc_jobs.
void apply_mp3_disc_preset(DataBuildSettings& settings);

/// The result of a data image.
struct DataBuildReport {
    std::filesystem::path image;      ///< The image file.
    std::string label;                ///< The volume label.
    u64 sectors{0};                   ///< The size of the image in 2048-byte sectors.
    u64 files{0};                     ///< The number of files.
    u64 folders{0};                   ///< The number of folders, without the root.
    u64 bytes{0};                     ///< The bytes of file data.
    u64 kept_files{0};                ///< With previous: the files of the earlier sessions in the image.
    u64 kept_folders{0};              ///< With previous: the folders of the earlier sessions in the image.
    u64 replaced{0};                  ///< With previous: the old files that a source replaced.
    u64 session_start{0};             ///< The first block of the session on the disc: 0, or session_start.
    std::optional<Mp3DiscCheck> mp3;  ///< With check_mp3: the check of the new files and folders.
};

/// Plans the image without writing it: the report gives the image file, the label and the exact size in sectors.
/// It fails as DataBuildJob does, but not for an image file that exists.
[[nodiscard]] Result<DataBuildReport> plan_data_image(const DataBuildSettings& settings);

/// Builds a data image. The progress is the part of the file data that is written. The image gets its name when it is
/// complete, so a cancel or a failure leaves no image, and keeps an old image that it was to replace.
///
/// It fails with invalid_argument for settings that cannot be written, with not_found for a source that does not
/// exist, with conflict when the image exists and overwrite is false and after a cancel, and with io for a file that
/// does not read or write.
class DataBuildJob final : public Job<DataBuildReport> {
public:
    /// Makes the job.
    /// @param settings  The sources, the image file and the file systems. DataBuildSettings::previous must live longer
    ///                  than the job.
    explicit DataBuildJob(DataBuildSettings settings) : settings_(std::move(settings)) {}

protected:
    /// Collects the files and writes the image.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<DataBuildReport> execute(const JobControl& control) override;

private:
    DataBuildSettings settings_;
};

}  // namespace dc::fs_jobs

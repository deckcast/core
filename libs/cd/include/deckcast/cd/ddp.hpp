// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DDP 2.00 compatible filesets of audio CDs, as described in docs/specs/ddp.md: write a fileset from a
/// disc layout and its audio, read a fileset back into a disc layout, and check its checksum files.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/burn.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::cd {

/// The file names that write_ddp() uses.
inline constexpr std::string_view ddp_id_name = "DDPID";
inline constexpr std::string_view ddp_map_name = "DDPMS";
inline constexpr std::string_view ddp_pq_name = "PQDESCR";
inline constexpr std::string_view ddp_main_data_name = "IMAGE.DAT";
inline constexpr std::string_view ddp_cd_text_name = "CDTEXT.BIN";
inline constexpr std::string_view ddp_md5_name = "CHECKSUM.MD5";
inline constexpr std::string_view ddp_crc32_name = "CHECKSUM.TXT";

/// The pregap of track 1 that write_ddp() puts at the start of the main data, in sectors (2 seconds).
inline constexpr std::int32_t ddp_first_pregap = 150;

/// The settings of a DDP fileset to write.
struct DdpWriteOptions {
    std::string master_id;  ///< The master identifier: up to 48 printable ASCII characters. It is not on the disc.
    bool checksums{true};   ///< Also write CHECKSUM.MD5 and CHECKSUM.TXT.
};

/// The PQ data of a fileset, as parse_ddp_pq() reads it.
struct DdpPq {
    DiscLayout layout;                  ///< The tracks, indexes, ISRCs, flags and UPC/EAN. It has no CD-TEXT.
    std::int32_t first_pregap{0};       ///< The time of index 1 of track 1, in sectors from the start of the main data.
    std::int32_t lead_out{0};           ///< The time of the lead-out, in sectors from the start of the main data.
    std::vector<std::string> warnings;  ///< Problems that do not stop a reader.
};

/// A DDP fileset that read_ddp() read.
struct DdpImage {
    DiscLayout layout;                  ///< The tracks, indexes, ISRCs, flags, UPC/EAN and CD-TEXT.
    std::filesystem::path main_data;    ///< The main data file.
    std::int32_t first_pregap{0};       ///< The sectors of the main data before index 1 of track 1.
    std::int32_t main_data_start{0};    ///< The first sector in the main data file (DSS of the map stream).
    std::string level;                  ///< The DDP level, for example "DDP 2.00".
    std::string master_id;              ///< The master identifier, without the spaces at the end.
    std::vector<std::string> warnings;  ///< Problems that do not stop a reader.
};

/// The result of the check of one file in a checksum file.
struct DdpChecksum {
    std::string checksum_file;  ///< The name of the checksum file.
    std::string file;           ///< The name of the checked file, as in the checksum file.
    std::string expected;       ///< The checksum in the checksum file, in lower case.
    std::string actual;         ///< The checksum of the file, in lower case. Empty when the file is missing.
    bool ok{false};             ///< The file exists and the two checksums are the same.
};

/// Makes the DDPID record of a fileset: 128 characters. It fails with invalid_argument for a master
/// identifier that is longer than 48 characters or that has characters other than printable ASCII.
[[nodiscard]] Result<std::vector<std::uint8_t>> make_ddp_id(const DiscLayout& layout, std::string_view master_id);

/// Makes the PQ file of a fileset: 64 characters for each packet. The main data starts with the
/// pregap of track 1 (first_pregap sectors), then the audio stream of the layout follows. The layout
/// must be valid (see validate_layout()) and shorter than 100 minutes.
[[nodiscard]] std::vector<std::uint8_t> make_ddp_pq(const DiscLayout& layout,
                                                    std::int32_t first_pregap = ddp_first_pregap);

/// Reads a PQ file. It fails with parse when a rule of the PQ file is broken (see docs/specs/ddp.md,
/// section 6.5), and with unsupported for a data track or four-channel audio.
[[nodiscard]] Result<DdpPq> parse_ddp_pq(std::span<const std::uint8_t> pq);

/// Writes a DDP fileset into a directory: DDPID, DDPMS, PQDESCR, IMAGE.DAT, CDTEXT.BIN when the layout
/// has CD-TEXT, and the checksum files. The directory is made when it does not exist; files with the
/// same names are replaced. The source gives the audio stream of the layout from LBA 0, as for
/// write_disc(); the fileset adds the 2-second pregap of track 1 as silence. It fails with
/// invalid_argument for a bad layout or master identifier, with conflict when progress cancels, with
/// io when a file cannot be written, and with the failure of the source.
[[nodiscard]] Result<void> write_ddp(const std::filesystem::path& directory, const DiscLayout& layout,
                                     const BurnSource& source, const DdpWriteOptions& options = {},
                                     const BurnProgress& progress = {});

/// Reads a DDP fileset from a directory. It finds the files from the map stream, and accepts file names
/// in any case. It fails with not_found for a missing file, with parse for a file that breaks a rule,
/// and with unsupported for a fileset that is not an audio CD. Problems that do not stop a reader go
/// into the warnings.
[[nodiscard]] Result<DdpImage> read_ddp(const std::filesystem::path& directory);

/// Gives a source of the audio stream of a fileset from LBA 0 (index 1 of track 1), for write_disc().
/// It fails with io when the main data file cannot be opened.
[[nodiscard]] Result<BurnSource> ddp_audio_source(const DdpImage& image);

/// Checks the files of a fileset against its checksum files: each file with the name extension .md5
/// (MD5) and each text file that starts with "[CRC32 Checksum]" (CRC-32). It fails with not_found when
/// the directory has no checksum file, and with io when a file cannot be read.
[[nodiscard]] Result<std::vector<DdpChecksum>> verify_ddp_checksums(const std::filesystem::path& directory);

}  // namespace dc::cd

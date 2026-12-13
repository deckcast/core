// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes data discs (2048-byte sectors, for example an ISO 9660 or UDF image) to CD-R, CD-RW, DVD
/// and BD media with MMC commands. The write model comes from the current profile of the drive:
/// - CD-R and CD-RW: one Mode 1 track at once (TAO), in a new session.
/// - DVD-R and DVD-RW (sequential): disc at once (DAO) with RESERVE TRACK, or incremental writing,
///   which can keep the disc appendable.
/// - DVD+R, DVD+R DL and BD-R: one track at the next writable address, then CLOSE TRACK and CLOSE
///   SESSION (the disc stays appendable) or a finalization.
/// - DVD-RAM, DVD+RW, DVD-RW (restricted overwrite) and BD-RE: a write from LBA 0. A new DVD+RW
///   gets a background format first.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

namespace dc::cd {

/// The bytes of user data in one data sector (Mode 1, and all DVD and BD sectors).
inline constexpr usize data_sector_bytes = 2048;

/// The sectors in one WRITE command of a data write: 32 KiB, one ECC block of a DVD.
inline constexpr s32 data_sectors_per_write = 16;

/// The smallest data track on a CD: 300 sectors (MMC). A shorter image is padded with zeros.
inline constexpr s32 min_cd_track_sectors = 300;

/// How a write puts the data on the disc.
enum class WriteModel {
    cd_track_at_once,  ///< CD-R and CD-RW: Write Parameters page, TAO, Mode 1.
    sequential_dvd,    ///< DVD-R and DVD-RW sequential: Write Parameters page, DAO or incremental.
    sequential_plus,   ///< DVD+R, DVD+R DL and BD-R: no Write Parameters page, close track and session.
    overwrite,         ///< DVD-RAM, DVD+RW, DVD-RW restricted overwrite and BD-RE: a write from LBA 0.
    read_only,         ///< A disc that Dub cannot write, or no disc.
};

/// Gives the write model of a profile.
[[nodiscard]] WriteModel write_model(u16 profile) noexcept;

/// The write types that a data write can ask for.
enum class DataWriteMode {
    automatic,      ///< CD: TAO. DVD-R: DAO, or incremental when the disc stays appendable.
    at_once,        ///< DVD-R: disc at once (one session). Not for CD (use track_at_once).
    track_at_once,  ///< CD: track at once.
    incremental,    ///< DVD-R: incremental writing in fixed packets.
};

/// The settings of a data write.
struct DataBurnOptions {
    BurnOptions burn;  ///< The speed, test write, BUFE and the waits. write_offset is not used.
    DataWriteMode mode{DataWriteMode::automatic};  ///< The write type.
    bool keep_appendable{false};  ///< Close the session but not the disc, so that a later session can follow.
    s32 layer_break{
        0};  ///< DVD-R DL and DVD+R DL: the sectors on layer 0, a multiple of 16. 0 keeps the drive's value.
};

/// The result of a data write.
struct DataBurnReport {
    u16 profile{profile::none};                    ///< The profile of the disc.
    WriteModel model{WriteModel::read_only};       ///< The write model of the profile.
    DataWriteMode mode{DataWriteMode::automatic};  ///< The write type that was used.
    s32 start{0};                                  ///< The LBA of the first sector of the data.
    s32 sectors{0};                                ///< The sectors written, with the padding.
    bool appendable{false};                        ///< The disc can take another session.
    bool formatted{false};                         ///< Dub started the background format of a new DVD+RW.
    s32 layer_break{0};  ///< The layer break that was set, or 0 when the drive kept its own value.
};

/// The largest layer 0 of a DVD+R DL: 2,086,912 sectors.
inline constexpr s32 dvd_plus_r_dl_layer0 = 2086912;

/// Gives a layer break that puts half of the data on each layer: the sectors rounded up to 32 KiB blocks,
/// halved and rounded up to a block. It is never more than l0_max. Data that fits on layer 0 alone gives 0.
[[nodiscard]] s32 balanced_layer_break(s64 sectors, s32 l0_max = dvd_plus_r_dl_layer0) noexcept;

/// Gives the next bytes of the data, in order. The writer asks for sectors * 2048 bytes, in parts of
/// whole sectors. A failure stops the write.
using DataSource = BurnSource;

/// Writes sectors sectors of 2048 bytes from the source to the disc in the drive, as one track in a
/// new session. The disc must be blank or appendable (for sequential media), or formatted (for
/// overwrite media; a new DVD+RW gets a background format). The writer pads the data with zeros to
/// the 32 KiB blocks of a DVD or BD, and to 300 sectors on a CD. It fails with invalid_argument for
/// no sectors or an option that the media does not have (a test write on DVD+R, DVD+RW and BD; DAO
/// with keep_appendable; DAO on a CD; a layer break on media other than DVD-R DL and DVD+R DL, on a
/// disc that is not blank, that is not a multiple of 16, that is larger than the L0 capacity, or that
/// puts more data on layer 1 than on layer 0), with unsupported for a disc that cannot be written (also a
/// BD-RE that is not formatted), with conflict for a closed disc or when progress cancels, with
/// invalid_argument when the data is larger than the free space, and with the failure of the drive
/// or of the source.
[[nodiscard]] Result<DataBurnReport> write_data_disc(Drive& drive, s64 sectors, const DataSource& source,
                                                     const DataBurnOptions& options = {},
                                                     const BurnProgress& progress = {});

}  // namespace dc::cd

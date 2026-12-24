// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Verify a written audio CD: read the disc again, compare it with the image sector by sector, and
/// calculate the MD5 of the image and of the disc. The comparison is dc::cd::verify_disc(): it
/// finds the shift between the disc and the image itself. Run it on a worker thread.

#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/verify.hpp>

#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The settings of a verification.
struct VerifySettings {
    int read_offset{0};  ///< The read offset correction of the drive that reads the disc, in samples.
    int max_reads{3};    ///< The reads of a sector that does not agree, before it counts as different.
};

/// The result of a verification.
struct DiscVerify {
    cd::VerifyReport compare;  ///< The comparison: the shift, and the different samples and sectors of each track.
    /// The MD5 of the image: the audio stream that was written, from LBA 0 to the lead-out.
    std::string image_md5;
    /// The MD5 of the disc: the audio read with the read offset correction, from LBA 0 to the lead-out.
    /// Samples before the first sector or after the last sector are zero. It is the same as image_md5
    /// when the disc is a correct copy with no shift.
    std::string disc_md5;
    s32 sectors{0};  ///< The sectors from LBA 0 to the lead-out.

    /// Tells if the disc is the same as the image: all samples agree, with no shift.
    [[nodiscard]] bool ok() const noexcept;
    /// Gives the number of sectors with different samples, on all tracks.
    [[nodiscard]] usize different_sectors() const noexcept;
};

/// Verifies a disc against its image. The source gives the same audio stream as the write:
/// layout_sectors() * 2352 bytes from LBA 0. The progress gives 0 to 1.
///
/// It fails like dc::cd::verify_disc(), with invalid_argument for a bad setting, and with conflict
/// after a cancel.
[[nodiscard]] Result<DiscVerify> verify_against(cd::DiscReader& reader, const cd::DiscLayout& layout,
                                                const cd::BurnSource& source, const VerifySettings& settings = {},
                                                const JobControl& control = {});

/// Gives the log of a verification, one line for each item: the result, the shift, the MD5 values,
/// and for each track its CRC-32 values and the times (m:ss.ff) of its different sectors. The list
/// of sectors of one track stops after max_sectors and tells how many more there are.
[[nodiscard]] std::vector<std::string> verify_log(const DiscVerify& result, usize max_sectors = 20);

}  // namespace dc::disc_jobs

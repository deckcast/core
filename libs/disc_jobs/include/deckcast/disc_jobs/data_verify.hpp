// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The verification of the data sectors of a written disc: DataVerify is the result, and DataVerifier reads the
/// sectors and compares them.

#include <deckcast/base/hash.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::disc_jobs {

/// The verification of a data disc: each sector of the image read back and compared.
struct DataVerify {
    s64 sectors{0};              ///< The sectors of the image that were compared.
    std::vector<s32> different;  ///< The LBAs of the sectors that are not the same (at most 100).
    s64 different_count{0};      ///< The number of sectors that are not the same.
    s64 unreadable{0};           ///< The number of sectors that the drive could not read (also in different).
    std::string image_md5;       ///< The MD5 of the image.
    std::string disc_md5;        ///< The MD5 of the sectors read from the disc (zeros for a sector that did not read).

    /// Tells if each sector is the same as the image.
    [[nodiscard]] bool ok() const noexcept { return different_count == 0; }
};

/// Reads blocks of 2048-byte sectors from a disc and compares them with an image. Call read() for each block, then
/// compare() for each sector of the block that the image has. Call finish() at the end.
class DataVerifier {
public:
    /// Makes the verifier.
    /// @param drive  The drive with the disc. It must live longer than the verifier.
    explicit DataVerifier(cd::Drive& drive) : drive_(drive) {}

    /// Reads a block with READ (10). A block that fails is read again one sector at a time. A sector that still fails
    /// has zeros and counts as unreadable when it is compared.
    /// @param lba    The first sector.
    /// @param count  The number of sectors, at most 65535.
    void read(s32 lba, usize count);

    /// Compares one sector of the block with the 2048 bytes of the image.
    /// @param index     The number of the sector in the block, from 0.
    /// @param expected  The bytes of the image.
    void compare(usize index, std::span<const u8> expected);

    /// Gives the result with the two MD5 values.
    [[nodiscard]] DataVerify finish();

private:
    cd::Drive& drive_;
    DataVerify result_;
    Md5 image_md5_;
    Md5 disc_md5_;
    s32 lba_{0};                // The first sector of the block.
    std::vector<u8> block_;     // The sectors of the block.
    std::vector<bool> failed_;  // The sectors of the block that did not read.
};

/// Gives one line for a verification, for example "Verify: the disc is the same as the image".
[[nodiscard]] std::string describe_data_verify(const DataVerify& verify);

}  // namespace dc::disc_jobs

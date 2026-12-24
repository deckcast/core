// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A block source of the 2048-byte user data of a disc image, where block N is sector (LBA) N. ISO 9660 and UDF give
/// absolute sector numbers, so a volume of a later session must read through this source. The image browser and the
/// sector map use it.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <vector>

namespace dc::fs_jobs {

/// A source of the 2048-byte user data of a disc image, where block N is sector (LBA) N. A sector of an audio track or
/// outside the tracks (the gap between two sessions) gives zeros.
class DiscUserSource final : public fs::BlockSource {
public:
    /// The sectors that one read of the image takes.
    static constexpr u32 run_sectors = 32;

    /// Makes the source of the sectors 0 to count - 1 of an image. The image must live longer than the source.
    DiscUserSource(fs::DiscImage& image, u64 count);

    /// Gives the size of one block: 2048 bytes.
    [[nodiscard]] u32 block_size() const noexcept override { return fs::kUserSectorBytes; }
    /// Gives the number of blocks.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }
    /// Reads the user data of count sectors from first.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    /// Reads the user data of one sector, or zeros for a sector that is not in a data track.
    Result<void> read_one(s32 lba, u8* dst);

    fs::DiscImage& image_;
    u64 count_;
    std::vector<u8> raw_;
};

}  // namespace dc::fs_jobs

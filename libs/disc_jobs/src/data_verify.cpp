// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/mmc.hpp>
#include <deckcast/disc_jobs/data_verify.hpp>

#include <algorithm>

namespace dc::disc_jobs {

namespace {

/// The most LBAs that a verification lists.
constexpr usize kMaxListed = 100;

}  // namespace

/// Reads the whole block, or each sector alone after a failure.
void DataVerifier::read(s32 lba, usize count) {
    constexpr usize kBytes = cd::data_sector_bytes;
    lba_ = lba;
    block_.resize(count * kBytes);
    failed_.assign(count, false);
    if (drive_.read_data(lba, static_cast<u16>(count), block_).ok()) {
        return;
    }
    for (usize i = 0; i < count; ++i) {
        const auto one = std::span<u8>(block_).subspan(i * kBytes, kBytes);
        if (!drive_.read_data(lba + static_cast<s32>(i), 1, one).ok()) {
            std::fill(one.begin(), one.end(), u8{0});
            failed_[i] = true;
        }
    }
}

/// Counts a sector that is different or did not read, and adds the bytes to the MD5 values.
void DataVerifier::compare(usize index, std::span<const u8> expected) {
    const auto got = std::span<const u8>(block_).subspan(index * cd::data_sector_bytes, cd::data_sector_bytes);
    ++result_.sectors;
    if (failed_[index] || !std::equal(expected.begin(), expected.end(), got.begin(), got.end())) {
        ++result_.different_count;
        result_.unreadable += failed_[index] ? 1 : 0;
        if (result_.different.size() < kMaxListed) {
            result_.different.push_back(lba_ + static_cast<s32>(index));
        }
    }
    image_md5_.update(expected);
    disc_md5_.update(got);
}

/// Completes the MD5 values.
DataVerify DataVerifier::finish() {
    result_.image_md5 = image_md5_.finish_hex();
    result_.disc_md5 = disc_md5_.finish_hex();
    return std::move(result_);
}

/// Says if the disc is the same, or how many sectors differ.
std::string describe_data_verify(const DataVerify& verify) {
    if (verify.ok()) {
        return "Verify: the disc is the same as the image (MD5 " + verify.disc_md5 + ")";
    }
    std::string line = "Verify: " + std::to_string(verify.different_count) + " of " + std::to_string(verify.sectors) +
                       " sectors are not the same";
    if (verify.unreadable > 0) {
        line += ", " + std::to_string(verify.unreadable) + " could not be read";
    }
    return line + ", first at LBA " + std::to_string(verify.different.front());
}

}  // namespace dc::disc_jobs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/disc_user_source.hpp>

#include <deckcast/fs/cd_sector.hpp>

#include <algorithm>

namespace dc::fs_jobs {

namespace {

/// Gives the byte of a raw sector where its user data starts.
constexpr usize user_data_offset(fs::TrackMode mode) noexcept {
    return mode == fs::TrackMode::mode1 ? 16 : 24;
}

}  // namespace

/// Keeps the image and makes the buffer of one run of raw sectors.
DiscUserSource::DiscUserSource(fs::DiscImage& image, u64 count)
    : image_(image), count_(count), raw_(usize{run_sectors} * fs::kRawSectorBytes) {}

/// Reads runs of the sectors of one data track, and one sector at a time where a run crosses a track or leaves the data
/// tracks.
Result<void> DiscUserSource::read(u64 first, u32 count, std::span<u8> out) {
    if (first + count > count_ || out.size() < usize{count} * fs::kUserSectorBytes) {
        return fail(ErrorCode::invalid_argument, "The read is outside the image");
    }
    const auto& layout = image_.layout();
    for (u32 done = 0; done < count;) {
        const auto lba = static_cast<s32>(first + done);
        const u32 n = std::min(run_sectors, count - done);
        u8* dst = out.data() + usize{done} * fs::kUserSectorBytes;
        const auto track = layout.track_at(lba);
        const bool data = track && layout.tracks[*track].mode != fs::TrackMode::audio &&
                          lba + static_cast<s32>(n) <= layout.tracks[*track].end;
        if (!data) {
            // One sector at a time where the run crosses a track or leaves the data tracks.
            if (auto r = read_one(lba, dst); !r.ok()) {
                return r;
            }
            ++done;
            continue;
        }
        if (auto r = image_.read_raw(lba, n, raw_); !r.ok()) {
            return r;
        }
        const usize offset = user_data_offset(layout.tracks[*track].mode);
        for (u32 i = 0; i < n; ++i) {
            std::copy_n(raw_.data() + usize{i} * fs::kRawSectorBytes + offset, fs::kUserSectorBytes,
                        dst + usize{i} * fs::kUserSectorBytes);
        }
        done += n;
    }
    return {};
}

/// Reads the user data of one sector, or zeros for a sector that is not in a data track.
Result<void> DiscUserSource::read_one(s32 lba, u8* dst) {
    const auto& layout = image_.layout();
    const auto track = layout.track_at(lba);
    if (!track || layout.tracks[*track].mode == fs::TrackMode::audio) {
        std::fill_n(dst, fs::kUserSectorBytes, u8{0});
        return {};
    }
    if (auto r = image_.read_raw(lba, 1, std::span<u8>(raw_.data(), fs::kRawSectorBytes)); !r.ok()) {
        return r;
    }
    const usize offset = user_data_offset(layout.tracks[*track].mode);
    std::copy_n(raw_.data() + offset, fs::kUserSectorBytes, dst);
    return {};
}

}  // namespace dc::fs_jobs

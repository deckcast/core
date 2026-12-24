// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/drive.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace dc::cd {

namespace {

/// The distance of the cache defeat read, in sectors.
constexpr s32 cache_distance = 2000;

/// The speed of a DPM measure: 10x (1764 kB/s), at a constant angular velocity.
constexpr u16 dpm_kbps = 1764;

/// The most sectors of one READ (10) command.
constexpr u32 data_part_sectors = 32;

/// Gives a sector that is far from lba on the disc, or at the other end of a short disc.
constexpr s32 far_sector(s32 lba, s32 disc_end) noexcept {
    s32 far = lba + cache_distance;
    if (far >= disc_end) {
        far = lba - cache_distance;
    }
    if (far < 0) {
        far = lba < disc_end / 2 ? disc_end - 1 : 0;
    }
    return far;
}

}  // namespace

/// Fails: the subclass has no audio read.
Result<void> DiscReader::read(s32 /*lba*/, u32 /*count*/, std::span<u8> /*audio*/, std::span<u8> /*c2*/) {
    return fail(ErrorCode::unsupported, "This reader cannot read audio sectors");
}

/// Fails: the subclass has no raw read.
Result<void> DiscReader::read_raw(s32 /*lba*/, u32 /*count*/, SubchannelMode /*subchannel*/, std::span<u8> /*out*/) {
    return fail(ErrorCode::unsupported, "This reader cannot read raw sectors");
}

/// Fails: the subclass has no data read.
Result<void> DiscReader::read_data(s32 /*lba*/, u32 /*count*/, std::span<u8> /*out*/) {
    return fail(ErrorCode::unsupported, "This reader cannot read data sectors");
}

/// Reads the steady clock.
f64 DiscReader::clock() const {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// Reads sectors with READ CD, and separates the C2 pointers from the audio.
Result<void> DriveReader::read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) {
    if (audio.size() < usize{count} * sector_bytes || (!c2.empty() && c2.size() < usize{count} * c2_bytes)) {
        return fail(ErrorCode::invalid_argument, "The buffers are too small for the sectors");
    }
    if (c2.empty() || !c2_) {
        return drive_.read_audio(lba, count, C2Mode::none, SubchannelMode::none, audio);
    }
    const usize size = read_cd_sector_size(C2Mode::pointers, SubchannelMode::none);
    buffer_.resize(usize{count} * size);
    if (auto read = drive_.read_audio(lba, count, C2Mode::pointers, SubchannelMode::none, buffer_); !read.ok()) {
        return read;
    }
    for (usize i = 0; i < count; ++i) {
        std::memcpy(audio.data() + i * sector_bytes, buffer_.data() + i * size, sector_bytes);
        std::memcpy(c2.data() + i * c2_bytes, buffer_.data() + i * size + sector_bytes, c2_bytes);
    }
    return {};
}

/// Sends READ CD for raw sectors.
Result<void> DriveReader::read_raw(s32 lba, u32 count, SubchannelMode subchannel, std::span<u8> out) {
    return drive_.read_raw(lba, count, subchannel, out);
}

/// Sends one READ (10) for each part.
Result<void> DriveReader::read_data(s32 lba, u32 count, std::span<u8> out) {
    if (out.size() < usize{count} * data_sector_bytes) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small for the sectors");
    }
    for (u32 done = 0; done < count;) {
        const u32 n = std::min(data_part_sectors, count - done);
        auto ok = drive_.read_data(lba + static_cast<s32>(done), static_cast<u16>(n),
                                   out.subspan(usize{done} * data_sector_bytes, usize{n} * data_sector_bytes));
        if (!ok.ok()) {
            return ok;
        }
        done += n;
    }
    return {};
}

/// Reads one audio sector far from lba.
void DriveReader::defeat_cache(s32 lba, s32 disc_end) {
    std::vector<u8> sector(sector_bytes);
    (void)drive_.read_audio(far_sector(lba, disc_end), 1, C2Mode::none, SubchannelMode::none, sector);
}

/// Reads one raw sector far from lba.
void DriveReader::defeat_raw_cache(s32 lba, s32 disc_end) {
    std::vector<u8> sector(sector_bytes);
    (void)drive_.read_raw(far_sector(lba, disc_end), 1, SubchannelMode::none, sector);
}

/// Sets CAV for the measure and the default speed after it. A drive that refuses keeps its speed.
void DriveReader::set_dpm_speed(bool on) {
    (void)(on ? drive_.set_speed(dpm_kbps, Rotation::cav) : drive_.set_speed(0xFFFF, Rotation::clv));
}

/// Reads the sector, then reads the clock.
Result<f64> ReaderDpmProbe::timed_read(s32 lba) {
    auto read = reader_.read_raw(lba, 1, SubchannelMode::none, sector_);
    const f64 now = reader_.clock();
    if (!read.ok()) {
        return read.error();
    }
    return now;
}

}  // namespace dc::cd

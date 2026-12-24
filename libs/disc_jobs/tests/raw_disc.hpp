// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated disc for raw reads: sectors with a known content, a sub-channel with CD+G packs, and
/// sectors that read wrong or fail. The image and CD+G tests and benchmarks use it.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdg.hpp>
#include <deckcast/cd/disc_reader.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace dc::disc_jobs::test {

/// Gives byte i of the emulated sector lba: a pattern that differs for each sector.
inline u8 sector_byte(s32 lba, usize i) {
    return static_cast<u8>((static_cast<usize>(lba) * 7U + i * 13U + (i >> 8U)) & 0xFFU);
}

/// Makes CD+G packs for sectors sectors: each pack is a graphics pack with a counter in its data and
/// good parity, or (each fifth pack) an empty pack of zeros.
inline std::vector<u8> make_cdg_packs(s32 sectors) {
    std::vector<u8> packs(static_cast<usize>(sectors) * cd::subchannel_sector_bytes, 0);
    for (usize p = 0; p < packs.size() / cd::cdg_pack_bytes; ++p) {
        if (p % 5 == 4) {
            continue;
        }
        auto pack = std::span<u8>(packs).subspan(p * cd::cdg_pack_bytes, cd::cdg_pack_bytes);
        pack[0] = cd::cdg_command;
        pack[1] = 6;  // Tile block.
        for (usize i = 4; i < 20; ++i) {
            pack[i] = static_cast<u8>((p * 3 + i) & 0x3FU);
        }
        cd::cdg_add_parity(pack);
    }
    return packs;
}

/// An emulated disc for raw reads.
class RawDisc final : public cd::DiscReader {
public:
    /// Makes a disc of sectors sectors from LBA 0. The main data of each sector is sector_byte().
    explicit RawDisc(s32 sectors) : sectors_(sectors), sub_(static_cast<usize>(sectors) * 96, 0) {}

    /// Sets the first bytes of a sector, for example a sync pattern and a mode byte.
    void set_header(s32 lba, std::vector<u8> header) { headers_[lba] = std::move(header); }

    /// Sets the raw sub-channel of all sectors (96 bytes each). raw reads give it; rw reads give rw.
    void set_subchannel(std::vector<u8> raw, std::vector<u8> rw = {}) {
        sub_ = std::move(raw);
        rw_ = std::move(rw);
    }

    /// Makes the next times reads of lba give wrong main data.
    void wrong_reads(s32 lba, int times) { wrong_[lba] = times; }

    /// Makes the next times reads of lba give a wrong sub-channel.
    void wrong_subchannel(s32 lba, int times) { wrong_sub_[lba] = times; }

    /// Makes each read that includes lba fail.
    void fail_always(s32 lba) { failing_[lba] = true; }

    /// Makes reads with the raw sub-channel fail, as on a drive that does not support them.
    void refuse_raw_subchannel() { refuse_raw_ = true; }

    /// Gives the number of read commands.
    [[nodiscard]] int reads() const noexcept { return reads_; }

    /// Makes the disc turn at a constant angular velocity, one turn in period seconds, with the spiral of a CD of a
    /// track pitch in mm: each read waits for 0.3 to 2.6 turns of command time, then for its sector, and clock()
    /// gives the emulated time.
    void spin(f64 period, f64 pitch) {
        period_ = period;
        pitch_ = pitch;
    }
    /// Gives the turns of a sector from sector 0 on the spiral of spin().
    [[nodiscard]] f64 turns(s32 lba) const {
        const f64 a = (58.0 * 58.0 - 25.0 * 25.0) / 333000.0;
        return (std::sqrt(625.0 + (lba + 150.0) * a) - std::sqrt(625.0 + 150.0 * a)) / pitch_;
    }
    /// Gives the emulated time.
    [[nodiscard]] f64 clock() const override { return now_; }
    /// Counts the calls that turn the DPM speed on, and the calls that turn it off.
    void set_dpm_speed(bool on) override { ++(on ? dpm_on : dpm_off); }

    int dpm_on{0};   ///< The calls of set_dpm_speed(true).
    int dpm_off{0};  ///< The calls of set_dpm_speed(false).

    /// Gives the main data of a sector as it is on the disc.
    [[nodiscard]] std::vector<u8> sector(s32 lba) const {
        std::vector<u8> out(cd::sector_bytes);
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = sector_byte(lba, i);
        }
        if (auto h = headers_.find(lba); h != headers_.end()) {
            std::memcpy(out.data(), h->second.data(), std::min(h->second.size(), out.size()));
        }
        return out;
    }

    /// Fills the sectors, and applies the wrong reads and the failures.
    Result<void> read_raw(s32 lba, u32 count, cd::SubchannelMode subchannel, std::span<u8> out) override {
        ++reads_;
        if (refuse_raw_ && subchannel == cd::SubchannelMode::raw) {
            return fail(ErrorCode::io, "Invalid field in CDB");
        }
        if (subchannel == cd::SubchannelMode::rw && rw_.empty()) {
            return fail(ErrorCode::io, "Invalid field in CDB");
        }
        const usize size = cd::raw_read_size(subchannel);
        if (period_ > 0) {
            // The command time, then the wait for the sector under the head.
            const f64 earliest = now_ + period_ * (0.3 + 0.1 * static_cast<f64>((reads_ * 7) % 24));
            const f64 phase = turns(lba) - std::floor(turns(lba));
            now_ = period_ * (std::ceil(earliest / period_ - phase) + phase) + 0.0001;
        }
        for (u32 i = 0; i < count; ++i) {
            const s32 s = lba + static_cast<s32>(i);
            if (s < 0 || s >= sectors_ || failing_.count(s) != 0) {
                return fail(ErrorCode::io, "Unrecovered read error");
            }
        }
        for (u32 i = 0; i < count; ++i) {
            const s32 s = lba + static_cast<s32>(i);
            auto main = sector(s);
            if (auto w = wrong_.find(s); w != wrong_.end() && w->second != 0) {
                main[100] ^= 0x55U;
                main[200] = static_cast<u8>(reads_);
                if (w->second > 0) {
                    --w->second;
                }
            }
            u8* at = out.data() + usize{i} * size;
            std::memcpy(at, main.data(), main.size());
            if (subchannel != cd::SubchannelMode::none) {
                const auto& source = subchannel == cd::SubchannelMode::rw ? rw_ : sub_;
                std::memcpy(at + cd::sector_bytes, source.data() + static_cast<usize>(s) * 96, 96);
                if (auto w = wrong_sub_.find(s); w != wrong_sub_.end() && w->second != 0) {
                    at[cd::sector_bytes + 30] ^= 0x15U;
                    if (w->second > 0) {
                        --w->second;
                    }
                }
            }
        }
        return {};
    }

private:
    s32 sectors_;
    std::vector<u8> sub_;
    std::vector<u8> rw_;
    std::map<s32, std::vector<u8>> headers_;
    std::map<s32, int> wrong_;
    std::map<s32, int> wrong_sub_;
    std::map<s32, bool> failing_;
    bool refuse_raw_{false};
    int reads_{0};
    f64 period_{0};
    f64 pitch_{0.0016};
    f64 now_{10.0};
};

}  // namespace dc::disc_jobs::test

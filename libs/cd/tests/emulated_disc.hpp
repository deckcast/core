// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated audio CD for the ripper and drive tests: known audio bytes, a TOC, and sectors that
/// give bad reads, C2 errors or read failures a set number of times.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace dc::cd::test {

/// The faults of one sector.
struct SectorFault {
    int bad_reads{0};      ///< The number of reads that give wrong bytes before the good reads.
    bool c2{false};        ///< True when the wrong reads have C2 errors.
    bool same_bad{false};  ///< True when every wrong read gives the same wrong bytes.
    int failures{0};       ///< The number of reads that fail before the other reads.
};

/// An audio CD with a TOC, known audio and faults.
class EmulatedDisc {
public:
    /// Makes a disc with tracks that start at the LBAs and end at the lead-out.
    EmulatedDisc(const std::vector<s32>& starts, s32 leadout) {
        int number = 1;
        for (const auto lba : starts) {
            TocTrack track;
            track.number = number++;
            track.lba = lba;
            toc.tracks.push_back(track);
        }
        toc.leadout = leadout;
    }

    /// Gives the audio byte at a position from the start of LBA 0. Bytes outside the audio are 0.
    [[nodiscard]] u8 byte_at(s64 position) const noexcept {
        if (position < 0 || position >= s64{toc.audio_leadout()} * s64{sector_bytes}) {
            return 0;
        }
        const auto x = static_cast<u64>(position) * 2654435761ULL;
        return static_cast<u8>((x >> 13U) ^ (x >> 29U));
    }

    /// Gives the expected audio bytes of a range of positions.
    [[nodiscard]] std::vector<u8> bytes(s64 from, s64 count) const {
        std::vector<u8> out(static_cast<usize>(count));
        for (s64 i = 0; i < count; ++i) {
            out[static_cast<usize>(i)] = byte_at(from + i);
        }
        return out;
    }

    /// Reads one sector as the drive does, with its faults. It gives false for a failed read.
    bool read_sector(s32 lba, std::span<u8> audio, std::span<u8> c2) {
        ++reads[lba];
        if (lba < 0 || lba >= toc.leadout) {
            return false;
        }
        auto it = faults.find(lba);
        if (it != faults.end() && it->second.failures > 0) {
            --it->second.failures;
            return false;
        }
        for (usize i = 0; i < sector_bytes; ++i) {
            audio[i] = byte_at(s64{lba} * s64{sector_bytes} + static_cast<s64>(i));
        }
        if (!c2.empty()) {
            std::fill(c2.begin(), c2.end(), u8{0});
        }
        if (it != faults.end() && it->second.bad_reads > 0) {
            const int n = it->second.bad_reads--;
            const auto noise = static_cast<u8>(it->second.same_bad ? 0x5A : 0x11 * n + 1);
            for (usize i = 100; i < 200; ++i) {
                audio[i] = static_cast<u8>(audio[i] ^ noise);
            }
            if (it->second.c2 && !c2.empty()) {
                c2[100 / 8] = 0xFF;
            }
        }
        return true;
    }

    Toc toc;                            ///< The TOC of the disc.
    std::map<s32, SectorFault> faults;  ///< The faults, by LBA.
    std::map<s32, int> reads;           ///< The number of reads of each sector.
};

/// A SectorReader that reads an emulated disc.
class EmulatedReader final : public SectorReader {
public:
    /// Makes a reader of a disc. With c2, it gives C2 pointers.
    EmulatedReader(EmulatedDisc& disc, bool c2) : disc_(disc), c2_(c2) {}

    /// Reads sectors from the emulated disc. A failed sector fails the whole read.
    Result<void> read(s32 lba, u32 count, std::span<u8> audio, std::span<u8> c2) override {
        ++commands;
        for (u32 i = 0; i < count; ++i) {
            auto a = audio.subspan(usize{i} * sector_bytes, sector_bytes);
            auto c = c2.empty() ? std::span<u8>{} : c2.subspan(usize{i} * c2_bytes, c2_bytes);
            if (!disc_.read_sector(lba + static_cast<s32>(i), a, c)) {
                return fail(ErrorCode::io, "Emulated read error");
            }
        }
        return {};
    }

    /// Tells if the reader gives C2 pointers.
    bool has_c2() const noexcept override { return c2_; }

    /// Counts the cache defeat calls.
    void defeat_cache(s32, s32) override { ++cache_defeats; }

    int commands{0};       ///< The number of read commands.
    int cache_defeats{0};  ///< The number of cache defeat calls.

private:
    EmulatedDisc& disc_;
    bool c2_;
};

}  // namespace dc::cd::test

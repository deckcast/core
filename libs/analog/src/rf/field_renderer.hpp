// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The third stage of the decode of a LaserDisc: it makes the samples of a field at four times the colour subcarrier.
/// The fields do not depend on each other, so many threads can do this stage at the same time.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <deque>
#include <memory>
#include <span>
#include <vector>

#include "field_finder.hpp"
#include "rf_demodulator.hpp"

namespace dc::analog::detail {

/// The chunks that the fields still use. The chunks do not change, so many threads can read them.
struct ChunkWindow {
    std::vector<std::shared_ptr<const RfChunk>> chunks;  ///< The chunks, in order and without gaps.

    /// Copies the samples of a signal. The part before the first chunk and after the last chunk gets zeros.
    /// @param signal  Gives the signal of a chunk.
    /// @param step    The samples of the capture for one sample of the signal.
    /// @param first   The first sample, from the start of the capture.
    /// @param out     Gets the samples.
    template <class Signal>
    void copy(Signal signal, usize step, s64 first, std::span<f32> out) const {
        std::fill(out.begin(), out.end(), 0.0F);
        const s64 end = first + static_cast<s64>(out.size());
        for (const auto& chunk : chunks) {
            const std::vector<f32>& from = signal(*chunk);
            const auto start = static_cast<s64>(chunk->start / step);
            const s64 a = std::max(first, start);
            const s64 b = std::min(end, start + static_cast<s64>(from.size()));
            if (a < b) {
                const auto part = std::span(from).subspan(static_cast<usize>(a - start), static_cast<usize>(b - a));
                std::copy(part.begin(), part.end(), out.subspan(static_cast<usize>(a - first)).begin());
            }
        }
    }
};

/// The place of the signals in the lines of a file, and the numbers of the levels. The numbers are those of the digital
/// interfaces SMPTE 244M and EBU Tech. 3280, times 64.
struct TbcLayout {
    /// Gives the layout for a system.
    [[nodiscard]] static const TbcLayout& of(VideoSystem system) noexcept;

    u32 width{0};
    f64 subcarrier{0.0};  ///< The frequency of the colour subcarrier.
    u32 burst_start{0};
    u32 burst_end{0};
    u32 active_start{0};
    u32 active_end{0};
    f64 blanking{0.0};     ///< The number of the blanking level.
    f64 black{0.0};        ///< The number of black. It is above the blanking level for NTSC.
    f64 white{0.0};        ///< The number of white.
    f64 burst_level{0.0};  ///< The amplitude of a correct burst, when the range from blanking to white is 1.
};

/// A field that is ready for the files.
struct RenderedField {
    bool first{true};
    bool found{true};
    u32 good_lines{0};
    u64 place{0};                   ///< The first sample of the field in the capture.
    f64 burst{0.0};                 ///< The amplitude of the burst, or 0 when the field has none.
    f64 noise{0.0};                 ///< The noise of the blanking level, when the range from blanking to white is 1.
    FieldCodes codes{};             ///< The codes of lines 16 to 18.
    std::vector<u16> samples;       ///< The rows of the field.
    std::vector<Dropout> dropouts;  ///< The weak parts. Dropout::row is the row in the field.
    std::vector<f64> lines;         ///< The corrected start of each row, in video samples of the capture.
};

/// Makes the samples of fields. Each thread has its own object.
class FieldRenderer {
public:
    /// Makes a renderer.
    /// @param standard    The numbers of the system.
    /// @param video_rate  The samples of the video in a second.
    FieldRenderer(const DiscStandard& standard, f64 video_rate);

    /// Makes a field.
    /// @param plan    The place of the lines.
    /// @param window  The chunks with the field and some lines more.
    /// @param out     Gets the field. Its memory is used again.
    void run(const FieldPlan& plan, const ChunkWindow& window, RenderedField& out);

private:
    /// Measures the burst of each line and corrects the starts of the lines with its phase.
    void lock_to_burst(RenderedField& out);
    /// Measures the blanking level and its noise.
    [[nodiscard]] f32 measure_blanking(const RenderedField& out, f64& noise) const;
    /// Makes the samples of one row as levels in row_.
    void resample_row(const RenderedField& out, usize row);
    /// Changes the weak parts of the carrier to parts of rows.
    void add_dropouts(const ChunkWindow& window, RenderedField& out) const;

    const DiscStandard& standard_;
    const TbcLayout& layout_;
    FieldShape shape_;
    f64 rate_;
    s64 origin_{0};            // The video sample of signal_[0].
    std::vector<f32> signal_;  // The video of the field.
    std::vector<f32> row_;
};

}  // namespace dc::analog::detail

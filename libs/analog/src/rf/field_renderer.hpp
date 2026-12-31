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
    f64 blanking{0.0};      ///< The number of the blanking level.
    f64 black{0.0};         ///< The number of black. It is above the blanking level for NTSC.
    f64 white{0.0};         ///< The number of white.
    f64 burst_level{0.0};   ///< The amplitude of a correct burst, when the range from blanking to white is 1.
    f64 burst_cycles{0.0};  ///< The length of a correct burst, in cycles of the subcarrier.
};

/// Reads a signal at places with an equal distance, with a filter that is almost exact.
/// @param signal  The signal.
/// @param start   The first place, in samples of the signal.
/// @param step    The distance of the places.
/// @param out     Gets the values.
void interpolate(std::span<const f32> signal, f64 start, f64 step, std::span<f32> out) noexcept;

/// A field that is ready for the files.
struct RenderedField {
    bool first{true};
    bool found{true};
    u32 good_lines{0};
    u64 place{0};                   ///< The first sample of the field in the capture.
    f64 steadiness{0.0};            ///< How equal the phase of the burst of a tape is on all lines, from 0 to 1.
    f64 burst{0.0};                 ///< The amplitude of the burst, or 0 when the field has none.
    f64 noise{0.0};                 ///< The noise of the blanking level, when the range from blanking to white is 1.
    FieldCodes codes{};             ///< The codes of lines 16 to 18.
    std::vector<u16> samples;       ///< The rows of the field.
    std::vector<u16> colour;        ///< The colour of a tape, around 32768. Empty for a disc.
    std::vector<Dropout> dropouts;  ///< The weak parts. Dropout::row is the row in the field.
    std::vector<f64> lines;         ///< The corrected start of each row, in video samples of the capture.
};

/// Makes the samples of fields. The subclasses do the steps that depend on the medium. Each thread has its own object.
class FieldRenderer {
public:
    /// Makes the renderer for a format.
    /// @param standard    The numbers of the format.
    /// @param video_rate  The samples of the video in a second.
    [[nodiscard]] static std::unique_ptr<FieldRenderer> create(const RfStandard& standard, f64 video_rate);

    /// Permits a delete with a pointer to this class.
    virtual ~FieldRenderer() = default;
    FieldRenderer(const FieldRenderer&) = delete;
    FieldRenderer& operator=(const FieldRenderer&) = delete;

    /// Makes a field.
    /// @param plan    The place of the lines.
    /// @param window  The chunks with the field and some lines more.
    /// @param out     Gets the field. Its memory is used again.
    void run(const FieldPlan& plan, const ChunkWindow& window, RenderedField& out);

protected:
    /// The video levels of a field.
    struct Levels {
        f32 blanking{0.0F};
        f32 gain{1.0F};  ///< The factor that makes the range from the pulses to blanking correct.
    };

    /// Keeps the numbers.
    FieldRenderer(const RfStandard& standard, f64 video_rate);

    /// Corrects the starts of the lines. The video of the field is in signal_.
    virtual void correct_lines(RenderedField& out) = 0;
    /// Measures the levels and the noise of the field.
    [[nodiscard]] virtual Levels measure_levels(RenderedField& out) const = 0;
    /// Does the work that needs the lines, after the rows are ready.
    virtual void finish(const ChunkWindow& window, RenderedField& out) = 0;
    /// Examines a row that is ready. Its levels are in row_, with blanking at 0.
    virtual void examine_row(u32 row, RenderedField& out) const = 0;

    /// Measures the mean level and the noise in the same part of each line.
    /// @param out     Has the lines.
    /// @param from    The start of the part, in seconds from the start of the line. It can be negative.
    /// @param length  The length in seconds.
    /// @param noise   Gets the noise.
    [[nodiscard]] f64 measure_part(const RenderedField& out, f64 from, f64 length, f64& noise) const;

    const RfStandard& standard_;
    const TbcLayout& layout_;
    FieldShape shape_;
    f64 rate_;
    s64 origin_{0};            // The video sample of signal_[0].
    std::vector<f32> signal_;  // The video of the field.
    std::vector<f32> row_;

private:
    /// Makes the samples of one row as levels in row_.
    void resample_row(const RenderedField& out, usize row);
    /// Changes the weak parts of the carrier to parts of rows.
    void add_dropouts(const ChunkWindow& window, RenderedField& out) const;
};

}  // namespace dc::analog::detail

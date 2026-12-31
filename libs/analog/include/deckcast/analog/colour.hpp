// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes a colour picture from a CompositeFrame: NTSC, PAL and PAL-M. The decoder measures the colour burst of each
/// line, so it does not depend on the phase that the metadata gives. For composite video it separates the luma and the
/// chroma with a comb filter that adapts to the picture. A frame without a colour burst gives a grey picture.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/media/video_picture.hpp>

#include <complex>
#include <vector>

namespace dc::analog {

/// The settings of a ColourDecoder.
struct ColourOptions {
    bool colour{true};            ///< Decode the colour. false gives a grey picture with all the luma detail.
    bool automatic_gain{true};    ///< Correct the colour strength with the level of the burst.
    bool conceal_dropouts{true};  ///< Fill dropouts from the lines above and below in the same field.
    f32 saturation{1.0F};         ///< The colour strength. 1 is normal.
    f32 hue{0.0F};                ///< The turn of the colours in degrees.
};

/// What the decoder measured in a frame.
struct ColourReport {
    bool colour{false};         ///< The frame has a colour burst, so the picture has colour.
    f64 burst_level{0.0};       ///< The mean amplitude of the burst. 1 is the range from black to white.
    f64 burst_steadiness{0.0};  ///< How well the phase of the burst fits from line to line: 1 is perfect, 0 is noise.
};

/// Decodes the colour of the frames of one capture. It keeps its work memory, so use one decoder for each thread.
class ColourDecoder {
public:
    /// Makes a decoder.
    /// @param info     The facts of the capture.
    /// @param options  The settings.
    explicit ColourDecoder(const CaptureInfo& info, const ColourOptions& options = {});

    /// Gives the width of the pictures.
    [[nodiscard]] u32 width() const noexcept { return width_; }
    /// Gives the height of the pictures.
    [[nodiscard]] u32 height() const noexcept { return height_; }

    /// Decodes the picture part of a frame.
    /// @param frame  A frame of the capture.
    /// @param out    Gets the picture.
    ColourReport decode(const CompositeFrame& frame, media::VideoPicture& out);

private:
    using Phasor = std::complex<f32>;

    /// The reference of one row: the number that turns the chroma to U + jV, and the sign of V.
    struct RowReference {
        Phasor turn{};
        f32 v_sign{1.0F};
    };

    /// Measures the burst of one field and fills the references of its rows.
    /// @return The sums for the report: the level and the steadiness.
    ColourReport measure_burst(const CompositeFrame& frame, u32 field);

    /// Moves the chroma of a row to the frequency 0 and limits its band.
    void demodulate(const CompositeFrame& frame, u32 row);

    /// Separates the luma and the chroma of a row of composite video with the rows of the same field.
    /// @param row   The row of the frame.
    /// @param base  The composite samples of the row, from the first sample of the picture.
    void comb(u32 row, const f32* base);

    /// Writes one row of the picture.
    void write_row(const CompositeFrame& frame, u32 row, media::VideoPicture& out);

    /// Fills the dropouts of the picture.
    void conceal(const CompositeFrame& frame, media::VideoPicture& out) const;

    CaptureInfo info_;
    ColourOptions options_;
    SystemTraits traits_;
    u32 width_{0};
    u32 height_{0};
    std::vector<f32> taps_;                 // The half of the symmetric low-pass filter, from the middle.
    std::vector<RowReference> references_;  // One for each row of the frame.
    std::vector<Phasor> bursts_;
    std::vector<f32> u_, v_;                 // The chroma of all the rows of the picture area, before the comb.
    std::vector<f32> low_;                   // The luma without the subcarrier, to compare lines.
    std::vector<f32> wide_u_, wide_v_;       // One row before the low-pass filter, with space at both ends.
    std::vector<f32> luma_, row_u_, row_v_;  // One output row.
    bool colour_{false};
};

/// Changes a picture to 8-bit RGBA for a display.
/// @param picture  The picture.
/// @param rgba     Gets width × height × 4 bytes.
void to_rgba(const media::VideoPicture& picture, std::vector<u8>& rgba);

}  // namespace dc::analog

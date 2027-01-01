// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The numbers of the recording formats that the raw decoder knows: how a LaserDisc or a tape carries the video of each
/// television system.

#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>

namespace dc::analog::detail {

/// The colour of a tape, which has its own carrier below the carrier of the luma ("colour under").
struct ColourUnder {
    f64 cycles{0.0};           ///< The cycles of the colour carrier in one line. 0 means that the format has none.
    bool quarter_turns{true};  ///< Both tracks turn the phase on each line, in opposite directions (NTSC). When it is
                               ///< false, only one track turns it (PAL).
    f64 burst_boost{1.0};      ///< The recorder amplifies the burst with this factor, but not the picture.
};

/// The numbers of one format and one television system, in hertz and seconds.
struct RfStandard {
    RfMedium medium{RfMedium::laserdisc};
    VideoSystem system{VideoSystem::ntsc};
    f64 line_rate{0.0};               ///< The lines in a second.
    f64 blanking{0.0};                ///< The frequency of the blanking level.
    f64 white{0.0};                   ///< The frequency of white.
    f64 sync{0.0};                    ///< The level of the synchronisation pulses, when blanking is 0 and white is 1.
    f64 emphasis_1{0.0};              ///< The time constant of the zero of the video pre-emphasis.
    f64 emphasis_2{0.0};              ///< The time constant of the pole of the video pre-emphasis.
    std::array<f64, 4> radio_band{};  ///< The band of the video carrier: stop, pass, pass, stop.
    f64 video_pass{0.0};              ///< The end of the pass band of the video.
    f64 video_stop{0.0};              ///< The start of the stop band of the video.
    std::array<f64, 2> sound{};       ///< The carriers of the sound channels. 0 means that the format has none here.
    /// The delay that the video has on the disc, in nanoseconds, at each frequency in MHz.
    std::array<std::array<f64, 2>, 7> delay{};
    /// The power of the frequency with which the playback of a tape makes the radio signal stronger. The heads lose a
    /// part of the high frequencies. 0 for a disc.
    f64 tilt{0.0};
    ColourUnder colour;  ///< The colour of a tape.

    /// Tells if the format is a tape. The levels of a tape change with the recorder, and its lines are less steady.
    [[nodiscard]] bool tape() const noexcept { return medium != RfMedium::laserdisc; }
};

/// Gives all the formats, in the order in which a test looks for them.
[[nodiscard]] std::span<const RfStandard> rf_standards() noexcept;

/// Gives the numbers of a format, or nullptr when the decoder does not know it.
[[nodiscard]] const RfStandard* find_standard(RfMedium medium, VideoSystem system) noexcept;

}  // namespace dc::analog::detail

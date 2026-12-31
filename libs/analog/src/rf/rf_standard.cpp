// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "rf_standard.hpp"

#include <algorithm>

namespace dc::analog::detail {

namespace {

constexpr f64 kNtscLines = 4.5e6 / 286.0;
constexpr f64 kPalLines = 15625.0;
/// The part of the range from the pulses to white that is above blanking.
constexpr f64 kNtscSync = -0.4;
constexpr f64 kPalSync = -3.0 / 7.0;

/// The pre-emphasis of VHS (SMPTE 32M, figure 9): T is 1.3 µs and X is 4.
constexpr f64 kTapeEmphasis = 1.3e-6;
constexpr f64 kTapeEmphasisRatio = 4.0;

/// This value gave the smallest noise and the smallest number of dropouts with six tapes.
constexpr f64 kTapeTilt = 0.75;

/// Gives the numbers of a tape format.
/// @param medium  VHS or S-VHS.
/// @param system  The television system.
/// @param tip     The frequency of the synchronisation pulses.
/// @param range   The change of the frequency from the pulses to white.
/// @param band    The end of the pass band and the start of the stop band of the video.
constexpr RfStandard tape(RfMedium medium, VideoSystem system, f64 tip, f64 range, std::array<f64, 2> band) {
    const bool lines_625 = system == VideoSystem::pal;
    RfStandard out;
    out.medium = medium;
    out.system = system;
    out.line_rate = lines_625 ? kPalLines : kNtscLines;
    out.sync = lines_625 ? kPalSync : kNtscSync;
    out.blanking = tip - range * out.sync / (1.0 - out.sync);
    out.white = tip + range;
    out.emphasis_1 = kTapeEmphasis;
    out.emphasis_2 = kTapeEmphasis / (1.0 + kTapeEmphasisRatio);
    // The lower side bands of the luma start above the band of the colour.
    out.radio_band =
        medium == RfMedium::vhs ? std::array{1.2e6, 1.9e6, 6.6e6, 8.4e6} : std::array{1.2e6, 1.9e6, 10.0e6, 12.0e6};
    out.tilt = kTapeTilt;
    out.video_pass = band[0];
    out.video_stop = band[1];
    // The colour carrier is 40 times the line rate, and 1/8 more for PAL (JVC Video Technical Guide, section 1).
    out.colour = system == VideoSystem::ntsc ? ColourUnder{40.0, true, 2.0} : ColourUnder{40.125, false, 1.0};
    return out;
}

constexpr RfStandard kVhsNtsc = tape(RfMedium::vhs, VideoSystem::ntsc, 3.4e6, 1.0e6, {2.4e6, 3.6e6});
constexpr RfStandard kVhsPal = tape(RfMedium::vhs, VideoSystem::pal, 3.8e6, 1.0e6, {2.4e6, 3.6e6});
constexpr RfStandard kVhsPalM = tape(RfMedium::vhs, VideoSystem::pal_m, 3.4e6, 1.0e6, {2.4e6, 3.6e6});
constexpr RfStandard kSuperNtsc = tape(RfMedium::svhs, VideoSystem::ntsc, 5.4e6, 1.6e6, {4.0e6, 5.6e6});
constexpr RfStandard kSuperPal = tape(RfMedium::svhs, VideoSystem::pal, 5.4e6, 1.6e6, {4.0e6, 5.6e6});

/// The LaserDisc standards IEC 60857 (NTSC) and IEC 60856 (PAL), then the tapes: SMPTE 32M and the JVC guide.
constexpr std::array kStandards{
    RfStandard{RfMedium::laserdisc,
               VideoSystem::ntsc,
               kNtscLines,
               8.1e6,
               8.1e6 + 1.7e6 * 100.0 / 140.0,
               kNtscSync,
               320.0e-9,
               120.0e-9,
               {3.2e6, 3.8e6, 12.5e6, 14.5e6},
               4.2e6,
               5.6e6,
               {146.25 * kNtscLines, 178.75 * kNtscLines},
               {{{0.0, 0.0}, {0.5, 0.0}, {2.0, -15.0}, {3.0, -45.0}, {3.58, -80.0}, {4.0, -135.0}, {4.2, -200.0}}},
               0.0,
               {}},
    RfStandard{RfMedium::laserdisc,
               VideoSystem::pal,
               kPalLines,
               7.1e6,
               7.9e6,
               kPalSync,
               400.0e-9,
               100.0e-9,
               {1.9e6, 2.8e6, 12.5e6, 14.5e6},
               4.9e6,
               6.2e6,
               {43.75 * kPalLines, 68.25 * kPalLines},
               {{{0.0, 0.0}, {0.5, 0.0}, {2.0, -10.0}, {3.0, -35.0}, {4.0, -85.0}, {4.43, -135.0}, {4.8, -200.0}}},
               0.0,
               {}},
    kVhsNtsc,
    kVhsPal,
    kVhsPalM,
    kSuperNtsc,
    kSuperPal,
};

}  // namespace

/// Gives the table.
std::span<const RfStandard> rf_standards() noexcept {
    return kStandards;
}

/// Searches the table.
const RfStandard* find_standard(RfMedium medium, VideoSystem system) noexcept {
    const auto* const it = std::find_if(kStandards.data(), kStandards.data() + kStandards.size(),
                                        [&](const auto& one) { return one.medium == medium && one.system == system; });
    return it == kStandards.data() + kStandards.size() ? nullptr : it;
}

}  // namespace dc::analog::detail

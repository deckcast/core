// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A generator for the radio signal of a LaserDisc and of a tape, for the tests and benchmarks. It has its own numbers
/// from IEC 60856, IEC 60857, SMPTE 32M and the JVC Video Technical Guide, and uses no code of the decoder.

#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/fft.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <numbers>
#include <numeric>
#include <random>
#include <span>
#include <vector>

#include "analog_test_util.hpp"

namespace dc::analog::test {

inline constexpr f64 kTurn = 2.0 * std::numbers::pi;
/// The sample rate of the generated captures.
inline constexpr f64 kRfRate = 40.0e6;

/// The numbers of one system.
struct DiscShape {
    VideoSystem system{VideoSystem::ntsc};
    u32 lines{525};
    f64 line_rate{4.5e6 / 286.0};
    f64 blanking{8.1e6};
    f64 white_shift{1.7e6 / 1.4};  ///< The shift of the carrier from blanking to white.
    f64 sync{-0.4};
    f64 emphasis_1{320.0e-9};
    f64 emphasis_2{120.0e-9};
    f64 subcarrier{315.0e6 / 88.0};
    f64 burst{0.2};
    u32 before{6};                             ///< The equalising pulses before the long pulses of the second field.
    u32 broad{6};                              ///< The long pulses.
    std::array<f64, 2> sound{146.25, 178.75};  ///< The sound carriers, in line rates.
    std::vector<std::array<f64, 2>> delay;     ///< How late the detail is on the disc: MHz and ns.
};

/// Gives the numbers of NTSC or PAL.
inline DiscShape disc_shape(VideoSystem system) {
    DiscShape shape;
    if (system == VideoSystem::pal) {
        shape.system = VideoSystem::pal;
        shape.lines = 625;
        shape.line_rate = 15625.0;
        shape.blanking = 7.1e6;
        shape.white_shift = 0.8e6;
        shape.sync = -3.0 / 7.0;
        shape.emphasis_1 = 400.0e-9;
        shape.emphasis_2 = 100.0e-9;
        shape.subcarrier = 4433618.75;
        shape.burst = 3.0 / 14.0;
        shape.before = 5;
        shape.broad = 5;
        shape.sound = {43.75, 68.25};
        shape.delay = {{0, 0}, {.5, 0}, {2, -10}, {3, -35}, {4, -85}, {4.43, -135}, {4.8, -200}};
    } else {
        shape.delay = {{0, 0}, {5, 0}};
    }
    return shape;
}

/// The settings of a generated capture.
struct RfOptions {
    VideoSystem system{VideoSystem::ntsc};
    f64 seconds{0.08};
    f64 noise{0.01};                             ///< The noise, compared with the video carrier.
    f64 speed{1.0};                              ///< The speed of the disc.
    std::array<f64, 2> tone{1000.0, 400.0};      ///< The sound of each channel, in hertz.
    f64 tone_level{0.5};                         ///< The deviation of the sound: 1 is 100 kHz.
    std::vector<u8> digital;                     ///< The T-values of the digital track.
    std::array<FieldCodes, 2> codes{};           ///< The codes of the lines 16 to 18 of both fields.
    std::array<f64, 2> loss{0.0, 0.0};           ///< The seconds between which the signal is missing.
    bool solid{false};                           ///< One very long vertical pulse, without the short breaks.
    std::function<f64(f64 row, f64 x)> picture;  ///< The luma for a row of the field and a place from 0 to 1.
};

/// The settings of a generated tape.
struct TapeOptions : RfOptions {
    RfMedium medium{RfMedium::vhs};
    /// The colour for a row of the field and a place from 0 to 1. The real part is U and the imaginary part is V, when
    /// the range from blanking to white is 1.
    std::function<std::complex<f64>(f64 row, f64 x)> colour;
    bool other_colour{false};  ///< The colour has no steady phase, as with MESECAM.
    bool long_play{false};     ///< The burst is not stronger than usual.
    f64 offset{0.0};           ///< The error of the carrier frequency of the recorder, in hertz.
    f64 wobble{0.0};           ///< The largest error of the time, in seconds. It changes with 50 Hz.
    f64 jump{0.0};  ///< The error of the time in each second field, in seconds, as from two heads that are not equal.
};

/// Filters a signal of any length with a frequency response.
/// @param signal    The signal. The filter also changes the part near the ends.
/// @param response  Gives the response for a frequency in hertz.
inline void filter_signal(std::vector<f32>& signal, const std::function<std::complex<f64>(f64)>& response) {
    const usize size = dsp::RealFft::next_valid_size(signal.size() + 4096);
    auto fft = dsp::RealFft::create(size);
    const usize count = signal.size();
    signal.resize(size, count == 0 ? 0.0F : signal.back());
    std::vector<std::complex<f32>> bins(size / 2 + 1);
    fft.value().forward(signal, bins);
    for (usize k = 0; k < bins.size(); ++k) {
        bins[k] *= std::complex<f32>(response(static_cast<f64>(k) * kRfRate / static_cast<f64>(size)));
    }
    fft.value().inverse(bins, signal);
    signal.resize(count);
}

/// Gives the phase of a delay that changes with the frequency.
/// @param table  Points with a frequency in MHz and a delay in ns.
/// @param f      The frequency in hertz.
inline f64 delay_angle(const std::vector<std::array<f64, 2>>& table, f64 f) {
    // A sum of small steps is sufficient for a test.
    constexpr int kSteps = 32;
    const f64 end = f / 1.0e6;
    f64 sum = 0.0;
    for (int i = 0; i < kSteps; ++i) {
        const f64 x = end * (i + 0.5) / kSteps;
        usize k = 1;
        while (k + 1 < table.size() && table[k][0] < x) {
            ++k;
        }
        const f64 part = std::clamp((x - table[k - 1][0]) / (table[k][0] - table[k - 1][0]), 0.0, 1.0);
        sum += table[k - 1][1] + part * (table[k][1] - table[k - 1][1]);
    }
    return -kTurn * sum * end / kSteps * 1.0e-3;
}

/// Gives a smooth edge of 0.15 µs.
/// @param seconds  The time from the middle of the edge.
inline f64 edge(f64 seconds) {
    return 0.5 + 0.5 * std::sin(std::numbers::pi * std::clamp(seconds / 0.15e-6, -0.5, 0.5));
}

/// Gives the level of the composite signal at a time: blanking is 0 and white is 1.
/// @param shape    The numbers of the system.
/// @param options  The settings.
/// @param time     The time of the disc, from the start of line 1 of the first field.
inline f64 composite_level(const DiscShape& shape, const RfOptions& options, f64 time) {
    const u32 halves = 2 * shape.lines;
    const f64 place = time * shape.line_rate * 2.0;  // In half lines.
    const auto half = static_cast<u64>(place);
    const auto in_frame = static_cast<u32>(half % halves);
    const f64 half_length = 0.5 / shape.line_rate;
    const f64 from_half = (place - static_cast<f64>(half)) * half_length;
    const auto pulse = [&](f64 from, f64 width) { return shape.sync * (edge(from) - edge(from - width)); };

    // The vertical pulses. NTSC has equalising pulses before the long pulses. PAL starts with the long pulses.
    const bool pal = shape.system == VideoSystem::pal;
    const u32 field_half = in_frame % shape.lines;
    const u32 broad = pal ? 0 : shape.before;
    if (field_half >= broad && field_half < broad + shape.broad) {
        return options.solid ? shape.sync : pulse(from_half, half_length - 4.7e-6);
    }
    if (field_half < broad + 2 * shape.broad || (pal && field_half >= shape.lines - shape.before)) {
        return pulse(from_half, 2.3e-6);
    }
    const f64 x = from_half + (in_frame % 2 == 0 ? 0.0 : half_length);
    f64 level = in_frame % 2 == 0 ? pulse(from_half, 4.7e-6) : 0.0;

    const bool first = in_frame < shape.lines;
    const u32 line = in_frame / 2;  // From 0 in the frame.
    const u32 row = first ? line : line - (shape.lines + 1) / 2 + (in_frame >= shape.lines + 1 ? 0 : 1);
    if (row < 9) {
        return level;
    }
    if (x > 5.6e-6 && x < 7.9e-6) {
        const u64 all_lines = half / 2;
        const f64 angle = pal ? kTurn * (all_lines % 2 == 0 ? 0.375 : -0.375) : 0.0;
        level += shape.burst * edge(x - 5.7e-6) * edge(7.8e-6 - x) * std::sin(kTurn * shape.subcarrier * time + angle);
    }
    const FieldCodes& codes = options.codes[first ? 0 : 1];
    if (row >= 15 && row < 18) {
        return level + (codes[row - 15] != 0 ? biphase_level(codes[row - 15], x) : 0.0);
    }
    const f64 across = (x - 11.0e-6) / 50.0e-6;
    if (row >= 24 && across > 0.0 && across < 1.0 && options.picture) {
        level += options.picture(row, across) * edge(x - 11.1e-6) * edge(60.9e-6 - x);
    }
    return level;
}

/// Makes the signal of the digital track: the changes, then the filters of the recording. The mean strength is 0.07.
/// @param options  The settings.
/// @param count    The number of samples.
inline std::vector<f32> digital_signal(const RfOptions& options, usize count) {
    std::vector<f32> out(count);
    const f64 bit = kRfRate / 4.3218e6 / options.speed;
    f64 end = 0.0;
    f32 level = 1.0F;
    usize at = 0;
    for (const u8 length : options.digital) {
        end += length * bit;
        for (; at < count && static_cast<f64>(at) < end; ++at) {
            out[at] = level;
        }
        if (at < count) {
            // The sample with the change has a part of both levels.
            out[at] = level * static_cast<f32>(1.0 - 2.0 * (static_cast<f64>(at) - end));
            ++at;
        }
        level = -level;
    }
    const std::vector<std::array<f64, 2>> delay = {{0, 0}, {.5, 0}, {.8, -50}, {1, -100}, {1.2, -180}, {1.4, -350}};
    filter_signal(out, [&](f64 f) {
        const std::complex<f64> s(0.0, kTurn * f);
        const std::complex<f64> high_pass = s * 75.0e-6 / (1.0 + s * 75.0e-6);
        const f64 low_pass = 1.0 / std::sqrt(1.0 + std::pow(f / 1.75e6, 16.0));
        return high_pass * (1.0 + s * 318.0e-9) / (1.0 + s * 5.0e-6) * low_pass *
               std::polar(1.0, delay_angle(delay, f)) * (f < 2.5e6 ? 1.0 : 0.0);
    });
    // The filters make the signal very weak, so the recorder amplifies the result.
    const f32 power = std::transform_reduce(out.begin(), out.end(), 0.0F, std::plus<>(), [](f32 v) { return v * v; });
    const f32 gain = 0.07F * std::sqrt(static_cast<f32>(count) / power);
    std::transform(out.begin(), out.end(), out.begin(), [gain](f32 v) { return gain * v; });
    return out;
}

/// Makes a capture. The largest value is less than 1.
/// @param options  The settings.
/// @return  The samples at kRfRate.
inline std::vector<f32> make_disc_capture(const RfOptions& options) {
    const DiscShape shape = disc_shape(options.system);
    const auto count = static_cast<usize>(options.seconds * kRfRate);
    std::vector<f32> video(count);
    for (usize i = 0; i < count; ++i) {
        // The capture starts in the middle of a field, as a real capture.
        const f64 time = static_cast<f64>(i) / kRfRate * options.speed + 0.011;
        video[i] = static_cast<f32>(composite_level(shape, options, time));
    }
    filter_signal(video, [&](f64 f) {
        const std::complex<f64> s(0.0, kTurn * f);
        const f64 low_pass = 1.0 / std::sqrt(1.0 + std::pow(f / 6.0e6, 12.0));
        return (1.0 + s * shape.emphasis_1) / (1.0 + s * shape.emphasis_2) * low_pass *
               std::polar(1.0, delay_angle(shape.delay, f));
    });

    std::vector<f32> out(count);
    f64 angle = 0.0;
    std::array<f64, 2> sound_angle{};
    for (usize i = 0; i < count; ++i) {
        const f64 time = static_cast<f64>(i) / kRfRate;
        const f64 turn = kTurn * options.speed / kRfRate;
        angle = std::fmod(angle + turn * (shape.blanking + shape.white_shift * static_cast<f64>(video[i])), kTurn);
        f64 value = std::cos(angle);
        for (usize channel = 0; channel < 2; ++channel) {
            const f64 shift =
                1.0e5 * options.tone_level * std::sin(kTurn * options.tone[channel] * time * options.speed);
            sound_angle[channel] =
                std::fmod(sound_angle[channel] + turn * (shape.sound[channel] * shape.line_rate + shift), kTurn);
            value += 0.1 * std::cos(sound_angle[channel]);
        }
        out[i] = static_cast<f32>(value);
    }

    if (!options.digital.empty()) {
        // The band of the digital track must have no part of the video carrier.
        filter_signal(out, [](f64 f) { return std::clamp((f - 1.75e6) / 0.25e6, 0.0, 1.0); });
        const std::vector<f32> digital = digital_signal(options, count);
        std::transform(out.begin(), out.end(), digital.begin(), out.begin(), std::plus<>());
    }
    std::mt19937 random(7);
    std::normal_distribution<f32> noise(0.0F, static_cast<f32>(options.noise));
    for (usize i = 0; i < count; ++i) {
        const f64 time = static_cast<f64>(i) / kRfRate;
        const bool missing = time >= options.loss[0] && time < options.loss[1];
        out[i] = 0.5F * ((missing ? 0.0F : out[i]) + noise(random));
    }
    return out;
}

/// Gives the colour signal of a tape without its carrier, for a time: the burst and the picture. The standards tell
/// that a composite signal is U sin + V cos, so the complex number is V - jU.
/// @param shape    The numbers of the system.
/// @param options  The settings.
/// @param time     The time of the tape, from the start of line 1 of the first field.
/// @param turn     Gets the quarter turns that the recorder adds to the line.
inline std::complex<f64> tape_colour_level(const DiscShape& shape, const TapeOptions& options, f64 time, s64& turn) {
    const auto half = static_cast<s64>(time * shape.line_rate * 2.0);
    const s64 line = half / 2;
    const f64 x = time - static_cast<f64>(line) / shape.line_rate;
    const s64 field = half / shape.lines;
    const s64 row = line - field * shape.lines / 2;
    const bool pal = shape.system != VideoSystem::ntsc;
    // The heads turn the phase in opposite directions (NTSC), or only one head turns it (PAL).
    turn = pal ? (field % 2 == 0 ? 0 : -line) : (field % 2 == 0 ? line : -line);
    if (row < 9) {
        return {};
    }
    const f64 sign = pal && line % 2 != 0 ? -1.0 : 1.0;
    std::complex<f64> uv;
    if (x > 5.0e-6 && x < 8.5e-6) {
        const f64 boost = pal || options.long_play ? 1.0 : 2.0;
        const f64 start = options.system == VideoSystem::pal_m ? 5.8e-6 : pal ? 5.6e-6 : 5.3e-6;
        const f64 length = (options.system == VideoSystem::pal ? 10.0 : 9.0) / shape.subcarrier;
        const f64 size = boost * shape.burst * edge(x - start) * edge(start + length - x);
        uv = size * (pal ? std::polar(1.0, 0.375 * kTurn) : std::complex<f64>(-1.0));
    }
    const f64 across = (x - 11.0e-6) / 50.0e-6;
    if (row >= 24 && across > 0.0 && across < 1.0 && options.colour) {
        uv = options.colour(static_cast<f64>(row), across);
    }
    const std::complex<f64> out(sign * uv.imag(), -uv.real());
    // The square of the line number gives phases that look random.
    return options.other_colour ? out * std::polar(1.0, 0.7 * static_cast<f64>(line * line % 1000)) : out;
}

/// Makes the capture of a tape. The largest value is less than 1.
/// @param options  The settings.
/// @return  The samples at kRfRate.
inline std::vector<f32> make_tape_capture(const TapeOptions& options) {
    DiscShape shape = disc_shape(options.system);
    shape.system = options.system;
    const bool pal = options.system == VideoSystem::pal;
    const bool super = options.medium == RfMedium::svhs;
    const f64 tip = (super ? 5.4e6 : pal ? 3.8e6 : 3.4e6) + options.offset;
    shape.white_shift = (super ? 1.6e6 : 1.0e6) / (1.0 - shape.sync);
    shape.blanking = tip - shape.sync * shape.white_shift;
    DiscShape luma = shape;
    luma.burst = 0.0;  // The colour has its own carrier.
    const f64 colour_rate = (options.system == VideoSystem::ntsc ? 40.0 : 40.125) * shape.line_rate;

    const auto count = static_cast<usize>(options.seconds * kRfRate);
    std::vector<f64> times(count);
    std::vector<f32> video(count);
    for (usize i = 0; i < count; ++i) {
        f64 time = static_cast<f64>(i) / kRfRate + 0.011;
        // The heads change some lines before the vertical pulses.
        const auto field = static_cast<s64>((time * shape.line_rate + 7.0) * 2.0 / shape.lines);
        time += options.wobble * std::sin(kTurn * 50.0 * time) + (field % 2 != 0 ? options.jump : 0.0);
        times[i] = time;
        video[i] = static_cast<f32>(composite_level(luma, options, time));
    }
    filter_signal(video, [&](f64 f) {
        const std::complex<f64> s(0.0, kTurn * f);
        const f64 low_pass = 1.0 / std::sqrt(1.0 + std::pow(f / (super ? 5.0e6 : 3.0e6), 12.0));
        return (1.0 + s * 1.3e-6) / (1.0 + s * 1.3e-6 / 5.0) * low_pass;
    });
    std::mt19937 random(7);
    std::normal_distribution<f32> noise(0.0F, static_cast<f32>(options.noise));
    std::vector<f32> out(count);
    f64 angle = 0.0;
    for (usize i = 0; i < count; ++i) {
        angle = std::fmod(angle + kTurn / kRfRate * (shape.blanking + shape.white_shift * static_cast<f64>(video[i])),
                          kTurn);
        s64 turn = 0;
        const std::complex<f64> colour = tape_colour_level(shape, options, times[i], turn);
        // The mixer of the recorder has the higher frequency, so the colour gets the opposite direction.
        const f64 carrier = std::fmod(colour_rate * times[i] + 0.25 * static_cast<f64>(turn % 4), 1.0);
        const f64 value = std::cos(angle) + 0.5 * (std::conj(colour) * std::polar(1.0, kTurn * carrier)).real();
        const f64 time = static_cast<f64>(i) / kRfRate;
        const bool missing = time >= options.loss[0] && time < options.loss[1];
        out[i] = 0.5F * ((missing ? 0.0F : static_cast<f32>(value)) + noise(random));
    }
    return out;
}

/// Writes a capture as 16-bit samples.
/// @param file     The path, with the extension .s16.
/// @param samples  The samples from -1 to 1.
inline void write_rf_file(const std::filesystem::path& file, std::span<const f32> samples) {
    std::vector<u16> words;
    words.reserve(samples.size());
    for (const f32 value : samples) {
        words.push_back(static_cast<u16>(static_cast<s16>(std::clamp(value, -1.0F, 1.0F) * 32767.0F)));
    }
    write_samples(file, words);
}

}  // namespace dc::analog::test

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A synthetic dance track with sections, for the structure, cue, loop and vocal tests. Each
/// section has a length in bars and the parts that play: kick, snare, hi-hats, bass, a held pad
/// chord and a synthetic voice (a harmonic tone with vibrato and slides).

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "drums.hpp"

namespace dc::analysis::test {

/// One section of a song.
struct SongPart {
    int bars{16};       ///< The length in bars of 4 beats.
    bool kick{true};    ///< A kick on each beat.
    bool snare{false};  ///< A snare on beats 2 and 4.
    bool hats{true};    ///< A hi-hat between the beats.
    bool bass{false};   ///< A bass note between the beats.
    bool pad{false};    ///< A held chord.
    bool voice{false};  ///< A sung melody.
};

/// A song: the tempo, the time of the first beat and the sections.
struct Song {
    double bpm{128.0};            ///< Beats per minute.
    double first_beat_s{0.5};     ///< The time of the first beat. The audio before it is silent.
    double tail_s{0.0};           ///< Silence after the last section.
    double sample_rate{44100.0};  ///< The sample rate.
    std::vector<SongPart> parts;  ///< The sections in time order.

    /// Gives the time of a bar line, counted from the first beat.
    [[nodiscard]] double bar_s(int bar) const { return first_beat_s + bar * 4.0 * 60.0 / bpm; }

    /// Gives the bar count of all sections.
    [[nodiscard]] int bars() const {
        int n = 0;
        for (const SongPart& p : parts) {
            n += p.bars;
        }
        return n;
    }
};

/// Gives the standard test song: intro (kick and hats, 16 bars), main (with bass and snare, 16
/// bars, voice from bar 20), breakdown (pad only, 8 bars), drop (all, 16 bars, voice from bar 44)
/// and outro (kick and hats, 16 bars).
inline Song standard_song() {
    Song s;
    s.parts = {
        {16, true, false, true, false, false, false},  // Intro: bars 0 to 15.
        {4, true, true, true, true, false, false},     // Main: bars 16 to 19.
        {12, true, true, true, true, false, true},     // Main with voice: bars 20 to 31.
        {8, false, false, false, false, true, false},  // Breakdown: bars 32 to 39.
        {4, true, true, true, true, false, false},     // Drop: bars 40 to 43.
        {12, true, true, true, true, false, true},     // Drop with voice: bars 44 to 55.
        {16, true, false, true, false, false, false},  // Outro: bars 56 to 71.
    };
    return s;
}

/// Adds a voice note: a harmonic tone with vibrato (5.5 Hz, ±40 cents), a slide into the note
/// and an envelope, from a start time for a length.
inline void add_voice_note(std::vector<float>& out, double rate, double start_s, double length_s, double hz,
                           double slide_cents) {
    const auto first = static_cast<std::size_t>(start_s * rate);
    const auto count = static_cast<std::size_t>(length_s * rate);
    double phase = 0.0;
    for (std::size_t i = 0; i < count && first + i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double slide = slide_cents * std::exp(-t * 12.0);
        const double vibrato = 40.0 * std::sin(2.0 * std::numbers::pi * 5.5 * t) * std::min(1.0, t * 3.0);
        const double f = hz * std::exp2((slide + vibrato) / 1200.0);
        phase += 2.0 * std::numbers::pi * f / rate;
        const double env = std::min(1.0, t * 30.0) * std::min(1.0, (length_s - t) * 20.0);
        double v = 0.0;
        for (int h = 1; h <= 8; ++h) {
            // A simple formant: harmonics near 700 Hz are louder.
            const double fh = f * h;
            const double formant = 1.0 / (1.0 + std::pow((fh - 700.0) / 600.0, 2.0));
            v += formant / h * std::sin(phase * h);
        }
        out[first + i] += static_cast<float>(0.22 * env * v);
    }
}

/// Makes interleaved stereo audio of a song.
inline std::vector<float> render(const Song& s) {
    const double beat = 60.0 / s.bpm;
    const double total = s.bar_s(s.bars()) + s.tail_s;
    const auto frames = static_cast<std::size_t>(total * s.sample_rate);
    std::vector<float> mono(frames, 0.0F);
    std::uint32_t seed = 777U;
    // Adds a drum hit: 0 kick, 1 snare, 2 hat (the sounds of drums.hpp).
    const auto hit = [&](double at, int kind) {
        const auto start = static_cast<std::size_t>(std::llround(at * s.sample_rate));
        const double length = kind == 0 ? 0.25 : (kind == 1 ? 0.15 : 0.04);
        const auto count = static_cast<std::size_t>(length * s.sample_rate);
        double phase = 0.0;
        for (std::size_t i = 0; i < count && start + i < frames; ++i) {
            const double t = static_cast<double>(i) / s.sample_rate;
            float v = 0.0F;
            if (kind == 0) {
                phase += 2.0 * std::numbers::pi * (50.0 + 100.0 * std::exp(-t * 30.0)) / s.sample_rate;
                v = static_cast<float>(0.7 * std::exp(-t * 12.0) * std::sin(phase));
            } else if (kind == 1) {
                v = static_cast<float>(0.35 * std::exp(-t * 25.0)) * noise(seed);
            } else {
                v = static_cast<float>(0.15 * std::exp(-t * 90.0)) * noise(seed);
            }
            mono[start + i] += v;
        }
    };
    // Adds a tone with a decay: the bass.
    const auto tone = [&](double at, double length, double hz, double level) {
        const auto start = static_cast<std::size_t>(at * s.sample_rate);
        const auto count = static_cast<std::size_t>(length * s.sample_rate);
        for (std::size_t i = 0; i < count && start + i < frames; ++i) {
            const double t = static_cast<double>(i) / s.sample_rate;
            const double env = std::min(1.0, t * 200.0) * std::exp(-t * 4.0);
            mono[start + i] += static_cast<float>(level * env * std::sin(2.0 * std::numbers::pi * hz * t));
        }
    };
    // The voice melody: one note for each beat pair, with a slide on each second note.
    constexpr double melody[] = {261.6, 293.7, 329.6, 293.7, 392.0, 329.6, 293.7, 261.6};
    int bar = 0;
    for (const SongPart& p : s.parts) {
        for (int b = 0; b < p.bars; ++b, ++bar) {
            const double bar_start = s.bar_s(bar);
            for (int i = 0; i < 4; ++i) {
                const double at = bar_start + i * beat;
                if (p.kick) {
                    hit(at, 0);
                }
                if (p.snare && i % 2 == 1) {
                    hit(at, 1);
                }
                if (p.hats) {
                    hit(at + beat / 2.0, 2);
                }
                if (p.bass) {
                    tone(at + beat / 2.0, beat / 2.0, 55.0, 0.35);
                }
            }
            if (p.voice) {
                for (int n = 0; n < 2; ++n) {
                    const double hz = melody[(bar * 2 + n) % 8];
                    add_voice_note(mono, s.sample_rate, bar_start + n * 2.0 * beat, 1.9 * beat, hz,
                                   n == 1 ? -150.0 : 0.0);
                }
            }
            if (p.pad) {
                const auto start = static_cast<std::size_t>(bar_start * s.sample_rate);
                const auto count = static_cast<std::size_t>(4.0 * beat * s.sample_rate);
                for (std::size_t i = 0; i < count && start + i < frames; ++i) {
                    const double t = static_cast<double>(start + i) / s.sample_rate;
                    double v = 0.0;
                    for (const double hz : {220.0, 277.2, 329.6}) {
                        v +=
                            std::sin(2.0 * std::numbers::pi * hz * t) + 0.3 * std::sin(4.0 * std::numbers::pi * hz * t);
                    }
                    mono[start + i] += static_cast<float>(0.08 * v);
                }
            }
        }
    }
    std::vector<float> stereo(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    return stereo;
}

}  // namespace dc::analysis::test

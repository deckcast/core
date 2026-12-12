// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A synthetic dance track with sections, for the structure, cue, loop and vocal tests. Each
/// section has a length in bars and the parts that play: kick, snare, hi-hats, bass, a held pad
/// chord and a synthetic voice (a harmonic tone with vibrato and slides).

#include <deckcast/base/types.hpp>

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
    f64 bpm{128.0};               ///< Beats per minute.
    f64 first_beat_s{0.5};        ///< The time of the first beat. The audio before it is silent.
    f64 tail_s{0.0};              ///< Silence after the last section.
    f64 sample_rate{44100.0};     ///< The sample rate.
    std::vector<SongPart> parts;  ///< The sections in time order.

    /// Gives the time of a bar line, counted from the first beat.
    [[nodiscard]] f64 bar_s(int bar) const { return first_beat_s + bar * 4.0 * 60.0 / bpm; }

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
inline void add_voice_note(std::vector<f32>& out, f64 rate, f64 start_s, f64 length_s, f64 hz, f64 slide_cents) {
    const auto first = static_cast<usize>(start_s * rate);
    const auto count = static_cast<usize>(length_s * rate);
    f64 phase = 0.0;
    for (usize i = 0; i < count && first + i < out.size(); ++i) {
        const f64 t = static_cast<f64>(i) / rate;
        const f64 slide = slide_cents * std::exp(-t * 12.0);
        const f64 vibrato = 40.0 * std::sin(2.0 * std::numbers::pi * 5.5 * t) * std::min(1.0, t * 3.0);
        const f64 f = hz * std::exp2((slide + vibrato) / 1200.0);
        phase += 2.0 * std::numbers::pi * f / rate;
        const f64 env = std::min(1.0, t * 30.0) * std::min(1.0, (length_s - t) * 20.0);
        f64 v = 0.0;
        for (int h = 1; h <= 8; ++h) {
            // A simple formant: harmonics near 700 Hz are louder.
            const f64 fh = f * h;
            const f64 formant = 1.0 / (1.0 + std::pow((fh - 700.0) / 600.0, 2.0));
            v += formant / h * std::sin(phase * h);
        }
        out[first + i] += static_cast<f32>(0.22 * env * v);
    }
}

/// Makes interleaved stereo audio of a song.
inline std::vector<f32> render(const Song& s) {
    const f64 beat = 60.0 / s.bpm;
    const f64 total = s.bar_s(s.bars()) + s.tail_s;
    const auto frames = static_cast<usize>(total * s.sample_rate);
    std::vector<f32> mono(frames, 0.0F);
    u32 seed = 777U;
    // Adds a drum hit: 0 kick, 1 snare, 2 hat (the sounds of drums.hpp).
    const auto hit = [&](f64 at, int kind) {
        const auto start = static_cast<usize>(std::llround(at * s.sample_rate));
        const f64 length = kind == 0 ? 0.25 : (kind == 1 ? 0.15 : 0.04);
        const auto count = static_cast<usize>(length * s.sample_rate);
        f64 phase = 0.0;
        for (usize i = 0; i < count && start + i < frames; ++i) {
            const f64 t = static_cast<f64>(i) / s.sample_rate;
            f32 v = 0.0F;
            if (kind == 0) {
                phase += 2.0 * std::numbers::pi * (50.0 + 100.0 * std::exp(-t * 30.0)) / s.sample_rate;
                v = static_cast<f32>(0.7 * std::exp(-t * 12.0) * std::sin(phase));
            } else if (kind == 1) {
                v = static_cast<f32>(0.35 * std::exp(-t * 25.0)) * noise(seed);
            } else {
                v = static_cast<f32>(0.15 * std::exp(-t * 90.0)) * noise(seed);
            }
            mono[start + i] += v;
        }
    };
    // Adds a tone with a decay: the bass.
    const auto tone = [&](f64 at, f64 length, f64 hz, f64 level) {
        const auto start = static_cast<usize>(at * s.sample_rate);
        const auto count = static_cast<usize>(length * s.sample_rate);
        for (usize i = 0; i < count && start + i < frames; ++i) {
            const f64 t = static_cast<f64>(i) / s.sample_rate;
            const f64 env = std::min(1.0, t * 200.0) * std::exp(-t * 4.0);
            mono[start + i] += static_cast<f32>(level * env * std::sin(2.0 * std::numbers::pi * hz * t));
        }
    };
    // The voice melody: one note for each beat pair, with a slide on each second note.
    constexpr f64 melody[] = {261.6, 293.7, 329.6, 293.7, 392.0, 329.6, 293.7, 261.6};
    int bar = 0;
    for (const SongPart& p : s.parts) {
        for (int b = 0; b < p.bars; ++b, ++bar) {
            const f64 bar_start = s.bar_s(bar);
            for (int i = 0; i < 4; ++i) {
                const f64 at = bar_start + i * beat;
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
                    const f64 hz = melody[(bar * 2 + n) % 8];
                    add_voice_note(mono, s.sample_rate, bar_start + n * 2.0 * beat, 1.9 * beat, hz,
                                   n == 1 ? -150.0 : 0.0);
                }
            }
            if (p.pad) {
                const auto start = static_cast<usize>(bar_start * s.sample_rate);
                const auto count = static_cast<usize>(4.0 * beat * s.sample_rate);
                for (usize i = 0; i < count && start + i < frames; ++i) {
                    const f64 t = static_cast<f64>(start + i) / s.sample_rate;
                    f64 v = 0.0;
                    for (const f64 hz : {220.0, 277.2, 329.6}) {
                        v +=
                            std::sin(2.0 * std::numbers::pi * hz * t) + 0.3 * std::sin(4.0 * std::numbers::pi * hz * t);
                    }
                    mono[start + i] += static_cast<f32>(0.08 * v);
                }
            }
        }
    }
    std::vector<f32> stereo(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    return stereo;
}

}  // namespace dc::analysis::test

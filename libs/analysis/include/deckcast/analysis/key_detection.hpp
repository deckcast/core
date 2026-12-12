// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Key detection: a chromagram of the track, compared with the Krumhansl-Kessler key profiles.

#include <deckcast/analysis/key.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>

namespace dc::analysis {

/// The settings of a KeyAnalyzer.
struct KeyOptions {
    f64 tuning_hz{440.0};  ///< The frequency of A4. Change it for music that is not at concert pitch.
};

/// The result of a key detection.
struct KeyEstimate {
    Key key;                       ///< The key with the best score.
    f64 confidence{0.0};           ///< From 0 to 1: how much better the best key is than the second best.
    std::array<f64, 24> scores{};  ///< The correlation of each key: index tonic for major, 12 + tonic for minor.
};

/// Finds the key of audio that comes in blocks. It adds the energy of each pitch class from
/// about 80 Hz to 2 kHz over the whole track (a chromagram), then gives the key whose profile has
/// the best correlation with it. Not real-time safe.
class KeyAnalyzer {
public:
    /// Makes an analyser for interleaved audio.
    KeyAnalyzer(f64 sample_rate, usize channels, const KeyOptions& options = {});

    /// Releases the analyser.
    ~KeyAnalyzer();

    /// Moves an analyser.
    KeyAnalyzer(KeyAnalyzer&& other) noexcept;

    /// Moves an analyser into this one.
    KeyAnalyzer& operator=(KeyAnalyzer&& other) noexcept;

    KeyAnalyzer(const KeyAnalyzer&) = delete;
    KeyAnalyzer& operator=(const KeyAnalyzer&) = delete;

    /// Adds interleaved audio. A partial frame at the end is ignored.
    void add(std::span<const f32> interleaved);

    /// Gives the chromagram so far: the relative energy of each pitch class, C first.
    [[nodiscard]] std::array<f64, 12> chroma() const noexcept;

    /// Gives the key, and starts again. It gives no value for audio without tonal energy (for
    /// example silence or audio shorter than one frame of about 0.2 s).
    [[nodiscard]] std::optional<KeyEstimate> finish();

private:
    struct State;
    std::unique_ptr<State> s_;
};

/// Gives the key whose profile has the best correlation with a chromagram (C first). It gives no
/// value for a chromagram that is all the same value.
[[nodiscard]] std::optional<KeyEstimate> key_of_chroma(const std::array<f64, 12>& chroma);

}  // namespace dc::analysis

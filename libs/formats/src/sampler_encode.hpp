// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The checks that the writers of the sampler formats (Akai, Ensoniq, Fairlight) share.

#include <deckcast/base/result.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/sample_bank.hpp>

namespace dc::formats::detail {

/// Checks that the audio is mono with frames and a rate, that the root key is a MIDI key, and that the loop is inside
/// the audio. It fails with invalid_argument.
[[nodiscard]] Result<void> check_sampler_audio(const PcmAudio& audio, const SampleInfo& info);

}  // namespace dc::formats::detail

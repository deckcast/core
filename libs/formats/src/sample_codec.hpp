// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal conversion between packed sample bytes and float samples.

#include <deckcast/formats/pcm.hpp>

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace dc::formats::detail {

/// The byte order of samples in a file.
enum class Endian { little, big };

/// Converts packed samples to float and appends them to out.
/// bytes.size() must be a multiple of bytes_per_sample(format); extra bytes at the end are ignored.
void decode_samples(std::span<const std::byte> bytes, SampleFormat format, Endian endian, std::vector<f32>& out);

/// Converts float samples to packed samples and appends them to out.
void encode_samples(std::span<const f32> samples, SampleFormat format, Endian endian, std::vector<std::byte>& out);

}  // namespace dc::formats::detail

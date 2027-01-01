// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the vector instructions of the processor, so that a program can select the fastest version of a function.

#include <deckcast/base/types.hpp>

namespace dc {

/// The groups of vector instructions that DeckCast has special versions for. Each level includes the levels before it.
enum class CpuLevel : u8 {
    base,    ///< The instructions that each processor of the target has (SSE2 on x86-64, NEON on Arm).
    avx2,    ///< AVX2 with FMA.
    avx512,  ///< AVX-512 F, BW, DQ and VL.
};

/// Gives the level of the processor. The operating system must also support its registers.
[[nodiscard]] CpuLevel cpu_level() noexcept;

}  // namespace dc

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Stops slow arithmetic on denormal floats. When audio fades to silence, filter states and gains
/// become very small numbers (denormals). On most CPUs, arithmetic on denormals is 10 to 100 times
/// slower. The audio thread must set the CPU to flush them to zero.

#include <deckcast/base/types.hpp>

#include <cstdint>

namespace dc::dsp {

/// Sets the CPU of the current thread to flush denormal floats to zero while the guard exists, and
/// then sets the old mode again. It uses FTZ and DAZ on x86 with SSE, and FZ on ARM64.
/// On other CPUs (for example x86 without SSE) it does nothing. Real-time safe.
class DenormalGuard {
public:
    /// Tells if this build can flush denormals on this CPU type.
    [[nodiscard]] static bool supported() noexcept;

    /// Saves the mode of the CPU and sets flush to zero.
    DenormalGuard() noexcept;

    /// Sets the saved mode again.
    ~DenormalGuard();

    DenormalGuard(const DenormalGuard&) = delete;
    DenormalGuard& operator=(const DenormalGuard&) = delete;

private:
    u64 saved_{0};
};

}  // namespace dc::dsp

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "kernels.hpp"

namespace dc::analog::detail {

/// Selects from the versions of the build.
const Kernels& kernels(CpuLevel level) noexcept {
#if defined(DC_ANALOG_X86_KERNELS)
    switch (level) {
        case CpuLevel::avx512: return kKernelsAvx512;
        case CpuLevel::avx2: return kKernelsAvx2;
        case CpuLevel::base: break;
    }
#else
    (void)level;
#endif
    return kKernelsBase;
}

}  // namespace dc::analog::detail

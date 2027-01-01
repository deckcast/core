// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The kernels for AVX2. CMakeLists.txt gives the options of the compiler.

#include "kernels.inl"

namespace dc::analog::detail {

const Kernels kKernelsAvx2 = kVersion;

}  // namespace dc::analog::detail

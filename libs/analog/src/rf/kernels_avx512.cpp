// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The kernels for AVX-512. CMakeLists.txt gives the options of the compiler.

#include "kernels.inl"

namespace dc::analog::detail {

const Kernels kKernelsAvx512 = kVersion;

}  // namespace dc::analog::detail

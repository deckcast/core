// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The kernels for each processor of the target. CMakeLists.txt gives the options of the compiler.

#include "kernels.inl"

namespace dc::analog::detail {

const Kernels kKernelsBase = kVersion;

}  // namespace dc::analog::detail

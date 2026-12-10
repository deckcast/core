// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes a Runtime from a table of NDI functions. load_runtime fills the table from the library.
/// The tests fill it with fake functions.

#include <memory>

#include <deckcast/ndi/runtime.hpp>

#include "ndi_api.hpp"

namespace dc::ndi::detail {

/// Makes a Runtime that calls the functions in the table. The table must stay valid while the
/// Runtime and the objects that it makes exist.
[[nodiscard]] std::shared_ptr<Runtime> make_runtime(const api::Functions& functions);

}  // namespace dc::ndi::detail

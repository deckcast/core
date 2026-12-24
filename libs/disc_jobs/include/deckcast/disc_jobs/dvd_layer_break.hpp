// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The layer break of a DVD-Video image that exists, for a write to a two-layer disc.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

namespace dc::disc_jobs {

/// Gives the layer break of a DVD-Video volume: the best VOBU start of a title on an ECC block in the second half of
/// the sectors. Gives 0 when the volume has no VIDEO_TS or fits on one layer, or when no VOBU is on an ECC block.
/// @param volume   The volume of the image.
/// @param sectors  The sectors of the image.
[[nodiscard]] u64 dvd_video_layer_break(fs::Volume& volume, u64 sectors);

}  // namespace dc::disc_jobs

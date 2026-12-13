// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The steps of a write that the audio writer (burn.cpp) and the data writer (data_burn.cpp) share.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

#include <functional>
#include <span>

namespace dc::cd::detail {

/// Tells if a sense means that the drive is busy and that a retry can succeed (not ready, ASC 04h).
[[nodiscard]] bool busy(const Sense& sense) noexcept;

/// Sends WRITE (10). While the drive is busy (its buffer is full), it waits and sends the command again.
[[nodiscard]] Result<void> write_sectors(Drive& drive, s32 lba, u16 count, std::span<u8> data,
                                         const BurnOptions& options);

/// Waits until the drive is ready after a background operation (TEST UNIT READY gives GOOD).
[[nodiscard]] Result<void> wait_until_ready(Drive& drive, const BurnOptions& options);

/// Sends SYNCHRONIZE CACHE, then waits until the drive is ready. A busy drive is not an error.
[[nodiscard]] Result<void> sync_and_wait(Drive& drive, const BurnOptions& options);

/// Reads the Write Parameters mode page, lets edit change it (from byte 0 of the page) and sends it back.
[[nodiscard]] Result<void> change_write_page(Drive& drive, const std::function<Result<void>(std::span<u8>)>& edit);

/// Reads READ TRACK INFORMATION of a track number. invisible_track gives the next track to write.
[[nodiscard]] Result<TrackInformation> track_information(Drive& drive, u32 track);

}  // namespace dc::cd::detail

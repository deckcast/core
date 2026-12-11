// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The ALSA raw MIDI back end of Linux. It uses the device files of the kernel (/dev/snd/midiCxDy)
/// and needs no library.

#include <deckcast/control/device.hpp>

#include <filesystem>
#include <memory>

namespace dc::control::detail {

/// Makes the raw MIDI back end. dev_dir has the device files (normally /dev/snd), and proc_dir
/// has the card information (normally /proc/asound). The tests use folders of their own.
[[nodiscard]] std::unique_ptr<MidiBackend> make_rawmidi_backend(std::filesystem::path dev_dir,
                                                                std::filesystem::path proc_dir);

}  // namespace dc::control::detail

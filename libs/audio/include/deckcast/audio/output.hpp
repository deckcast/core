// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sends the audio of an AudioSource to a playback device.

#include <deckcast/audio/device.hpp>
#include <deckcast/audio/source.hpp>
#include <deckcast/base/result.hpp>

#include <memory>
#include <vector>

namespace dc::audio {

/// The settings of an AudioOutput.
using OutputConfig = DeviceConfig;

/// Plays an AudioSource on a playback device. The audio thread calls render() of the source.
class AudioOutput final : public AudioDevice {
public:
    /// Opens a device for a source. The source must exist until the output is destroyed.
    /// The device does not start until start().
    [[nodiscard]] static Result<std::unique_ptr<AudioOutput>> open(const OutputConfig& config, AudioSource& source);

private:
    using AudioDevice::AudioDevice;
};

/// Lists the playback devices of an audio API.
[[nodiscard]] Result<std::vector<DeviceInfo>> list_playback_devices(Backend backend = Backend::automatic);

}  // namespace dc::audio

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Gets the audio of a capture device, for example a microphone or a line input, and gives it to an AudioSink.

#include <deckcast/audio/device.hpp>
#include <deckcast/audio/sink.hpp>
#include <deckcast/base/result.hpp>

#include <memory>
#include <vector>

namespace dc::audio {

/// The settings of an AudioInput.
using InputConfig = DeviceConfig;

/// Records a capture device. The audio thread of the device calls capture() of the sink. Use an InputBuffer as the
/// sink to play the audio on an output, because each device has its own clock.
class AudioInput final : public AudioDevice {
public:
    /// Opens a device for a sink. The sink must exist until the input is destroyed.
    /// The device does not start until start().
    [[nodiscard]] static Result<std::unique_ptr<AudioInput>> open(const InputConfig& config, AudioSink& sink);

private:
    using AudioDevice::AudioDevice;
};

/// Lists the capture devices of an audio API.
[[nodiscard]] Result<std::vector<DeviceInfo>> list_capture_devices(Backend backend = Backend::automatic);

}  // namespace dc::audio

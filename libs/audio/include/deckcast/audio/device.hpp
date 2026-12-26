// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts that playback devices and capture devices share. miniaudio selects the platform API: WASAPI, DirectSound
/// or WinMM on Windows, Core Audio on macOS, and PulseAudio, ALSA or JACK on Linux.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <memory>
#include <string>

namespace dc::audio {

/// The audio API that a device uses.
enum class Backend {
    automatic,  ///< The best API of the platform.
    null,       ///< No device. A thread asks for audio, or gives silence, at the device rate. Use it for tests.
};

/// How the audio API trades latency for safety against dropouts.
enum class Latency {
    low,   ///< Small buffers, for live use (DJ decks). Needs a fast, quiet system.
    safe,  ///< Larger buffers, for playback where latency is not important (players, radio).
};

/// One playback device or one capture device.
struct DeviceInfo {
    std::string id;          ///< An identifier for DeviceConfig::device_id. Do not show it to people.
    std::string name;        ///< The name to show to people.
    bool is_default{false};  ///< The system uses this device by default.
};

/// The settings of an AudioOutput or an AudioInput. The "program side" is the source of an output, or the sink of an
/// input.
struct DeviceConfig {
    Backend backend{Backend::automatic};  ///< The audio API.
    std::string device_id;                ///< A DeviceInfo::id, or empty for the default device.
    u32 sample_rate{0};                   ///< The rate of the program side. 0 uses the rate of the device.
    u16 channels{2};                      ///< The channel count of the program side. 0 uses that of the device.
    u32 period_frames{256};               ///< The frames in each call of the program side. 0 lets the API select.
    u32 periods{0};                       ///< The number of periods in the device buffer. 0 lets the API select.
    Latency latency{Latency::low};        ///< The latency profile, used when the API selects the sizes.
};

/// The base of AudioOutput and AudioInput: an open device with its audio thread. When the rate or the channel count of
/// the program side is not the same as that of the device, the device converts the audio.
class AudioDevice {
public:
    /// Stops and closes the device.
    virtual ~AudioDevice();

    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;

    /// Starts the audio thread.
    [[nodiscard]] Result<void> start();

    /// Stops the audio thread. When stop() returns, the audio thread does not use the program side.
    [[nodiscard]] Result<void> stop();

    /// Tells if the device is started.
    [[nodiscard]] bool running() const noexcept;

    /// Gives the sample rate of the program side.
    [[nodiscard]] u32 sample_rate() const noexcept;

    /// Gives the channel count of the program side.
    [[nodiscard]] u16 channels() const noexcept;

    /// Gives the number of periods in the device buffer.
    [[nodiscard]] u32 periods() const noexcept;

    /// Gives the period of the device in frames.
    [[nodiscard]] u32 period_frames() const noexcept;

    /// Gives the name of the audio API, for example "WASAPI" or "PulseAudio".
    [[nodiscard]] std::string backend_name() const;

    /// Gives the name of the device.
    [[nodiscard]] std::string device_name() const;

protected:
    struct Impl;

    /// Makes a device from its state.
    explicit AudioDevice(std::unique_ptr<Impl> impl) noexcept;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::audio

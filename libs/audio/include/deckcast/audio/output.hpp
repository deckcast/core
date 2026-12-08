// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sends the audio of an AudioSource to a playback device. It uses miniaudio, which selects the
/// platform API: WASAPI, DirectSound or WinMM on Windows, Core Audio on macOS, and PulseAudio,
/// ALSA or JACK on Linux.

#include <deckcast/audio/source.hpp>
#include <deckcast/base/result.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dc::audio {

/// The audio API that an output uses.
enum class Backend {
    automatic,  ///< The best API of the platform.
    null,       ///< No device. A thread asks for audio at the device rate. Use it for tests.
};

/// How the audio API trades latency for safety against dropouts.
enum class Latency {
    low,   ///< Small buffers, for live use (DJ decks). Needs a fast, quiet system.
    safe,  ///< Larger buffers, for playback where latency is not important (players, radio).
};

/// One playback device.
struct DeviceInfo {
    std::string id;          ///< An identifier for OutputConfig::device_id. Do not show it to people.
    std::string name;        ///< The name to show to people.
    bool is_default{false};  ///< The system uses this device by default.
};

/// The settings of an AudioOutput.
struct OutputConfig {
    Backend backend{Backend::automatic};  ///< The audio API.
    std::string device_id;                ///< A DeviceInfo::id, or empty for the default device.
    std::uint32_t sample_rate{0};         ///< The rate of the source. 0 uses the rate of the device.
    std::uint16_t channels{2};            ///< The channel count of the source. 0 uses that of the device.
    std::uint32_t period_frames{256};     ///< The frames in each render() call. 0 lets the API select.
    std::uint32_t periods{0};             ///< The number of periods in the device buffer. 0 lets the API select.
    Latency latency{Latency::low};        ///< The latency profile, used when the API selects the sizes.
};

/// Plays an AudioSource on a playback device. When the source rate or channel count is not the same
/// as that of the device, the output converts the audio.
class AudioOutput {
public:
    /// Opens a device for a source. The source must exist until the output is destroyed.
    /// The device does not start until start().
    [[nodiscard]] static Result<std::unique_ptr<AudioOutput>> open(const OutputConfig& config, AudioSource& source);

    /// Stops and closes the device.
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    /// Starts to call render() of the source on the audio thread.
    [[nodiscard]] Result<void> start();

    /// Stops the audio thread. When stop() returns, render() is not called.
    [[nodiscard]] Result<void> stop();

    /// Tells if the device is started.
    [[nodiscard]] bool running() const noexcept;

    /// Gives the sample rate that the source gets.
    [[nodiscard]] std::uint32_t sample_rate() const noexcept;

    /// Gives the channel count that the source gets.
    [[nodiscard]] std::uint16_t channels() const noexcept;

    /// Gives the number of periods in the device buffer.
    [[nodiscard]] std::uint32_t periods() const noexcept;

    /// Gives the period of the device in frames.
    [[nodiscard]] std::uint32_t period_frames() const noexcept;

    /// Gives the name of the audio API, for example "WASAPI" or "PulseAudio".
    [[nodiscard]] std::string backend_name() const;

    /// Gives the name of the device.
    [[nodiscard]] std::string device_name() const;

private:
    struct Impl;

    /// Makes an output from its state. Use open().
    explicit AudioOutput(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

/// Lists the playback devices of an audio API.
[[nodiscard]] Result<std::vector<DeviceInfo>> list_playback_devices(Backend backend = Backend::automatic);

}  // namespace dc::audio

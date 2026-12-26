// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The miniaudio objects of a device. Only the sources of dc_audio include this file.

#include <deckcast/audio/device.hpp>
#include <deckcast/audio/sink.hpp>
#include <deckcast/audio/source.hpp>

#include "miniaudio_config.hpp"

#include <memory>
#include <vector>

namespace dc::audio {

/// The state of a device. It does not move after it is made, because miniaudio keeps pointers to it.
struct AudioDevice::Impl {
    ma_context context{};
    ma_device device{};
    ma_device_id device_id{};
    AudioSource* source{nullptr};  ///< The program side of a playback device.
    AudioSink* sink{nullptr};      ///< The program side of a capture device.
    bool context_ready{false};
    bool device_ready{false};

    /// Makes an empty state.
    Impl() = default;

    /// Closes the device and the context.
    ~Impl();

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    /// Opens a playback device for a source, or a capture device for a sink. One of the two is null.
    [[nodiscard]] static Result<std::unique_ptr<Impl>> open(const DeviceConfig& config, AudioSource* source,
                                                            AudioSink* sink);

    /// The miniaudio callback. It runs on the audio thread and calls the program side.
    static void callback(ma_device* device, void* output, const void* input, ma_uint32 frames);

    /// Gives the channel count of the program side.
    [[nodiscard]] ma_uint32 channels() const noexcept {
        return source != nullptr ? device.playback.channels : device.capture.channels;
    }

    /// The values of the device side that playback and capture share.
    struct Side {
        const char* name;                      ///< The name of the device.
        ma_uint32 internalPeriods;             ///< The number of periods.
        ma_uint32 internalPeriodSizeInFrames;  ///< The length of one period.
    };

    /// Gives the values of the direction that is open.
    [[nodiscard]] Side side() const noexcept {
        const auto values = [](const auto& s) { return Side{s.name, s.internalPeriods, s.internalPeriodSizeInFrames}; };
        return source != nullptr ? values(device.playback) : values(device.capture);
    }
};

/// Lists the playback devices or the capture devices of an audio API.
[[nodiscard]] Result<std::vector<DeviceInfo>> list_devices(Backend backend, bool capture);

}  // namespace dc::audio

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/output.hpp>

#include "device_impl.hpp"

namespace dc::audio {

/// Opens a device for a source.
Result<std::unique_ptr<AudioOutput>> AudioOutput::open(const OutputConfig& config, AudioSource& source) {
    auto impl = Impl::open(config, &source, nullptr);
    if (!impl.ok()) {
        return impl.error();
    }
    return std::unique_ptr<AudioOutput>(new AudioOutput(std::move(impl).value()));
}

/// Lists the playback devices of an audio API.
Result<std::vector<DeviceInfo>> list_playback_devices(Backend backend) {
    return list_devices(backend, false);
}

}  // namespace dc::audio

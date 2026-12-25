// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/input.hpp>

#include "device_impl.hpp"

namespace dc::audio {

/// Opens a device for a sink.
Result<std::unique_ptr<AudioInput>> AudioInput::open(const InputConfig& config, AudioSink& sink) {
    auto impl = Impl::open(config, nullptr, &sink);
    if (!impl.ok()) {
        return impl.error();
    }
    return std::unique_ptr<AudioInput>(new AudioInput(std::move(impl).value()));
}

/// Lists the capture devices of an audio API.
Result<std::vector<DeviceInfo>> list_capture_devices(Backend backend) {
    return list_devices(backend, true);
}

}  // namespace dc::audio

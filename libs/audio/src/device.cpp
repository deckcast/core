// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "device_impl.hpp"

#include <deckcast/base/text.hpp>
#include <deckcast/dsp/denormal.hpp>

#include <cstring>
#include <span>
#include <string_view>

namespace dc::audio {

namespace {

/// Gives the English text of a miniaudio result code.
std::string ma_text(ma_result result) {
    return ma_result_description(result);
}

/// Makes a miniaudio context for a backend. The caller must call ma_context_uninit.
ma_result init_context(Backend backend, ma_context& context) {
    ma_context_config config = ma_context_config_init();
    if (backend == Backend::null) {
        const ma_backend backends[] = {ma_backend_null};
        return ma_context_init(backends, 1, &config, &context);
    }
    return ma_context_init(nullptr, 0, &config, &context);
}

/// Writes the bytes of a device id as hexadecimal text. Zero bytes at the end are not written.
std::string encode_id(const ma_device_id& id) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(&id);
    usize size = sizeof(ma_device_id);
    while (size > 1 && bytes[size - 1] == 0) {
        --size;
    }
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string text;
    text.reserve(size * 2);
    for (usize i = 0; i < size; ++i) {
        text.push_back(digits[bytes[i] >> 4U]);
        text.push_back(digits[bytes[i] & 0x0FU]);
    }
    return text;
}

using text::hex_digit_value;

/// Reads a device id from the text that encode_id() wrote. Gives false when the text is not valid.
bool decode_id(std::string_view text, ma_device_id& id) noexcept {
    std::memset(&id, 0, sizeof(id));
    if (text.size() % 2 != 0 || text.size() / 2 > sizeof(ma_device_id)) {
        return false;
    }
    auto* bytes = reinterpret_cast<unsigned char*>(&id);
    for (usize i = 0; i < text.size() / 2; ++i) {
        const int high = hex_digit_value(text[i * 2]);
        const int low = hex_digit_value(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        bytes[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

}  // namespace

/// Closes the device before the context.
AudioDevice::Impl::~Impl() {
    if (device_ready) {
        ma_device_uninit(&device);
    }
    if (context_ready) {
        ma_context_uninit(&context);
    }
}

/// Flushes denormal floats to zero for the program side.
void AudioDevice::Impl::callback(ma_device* device, void* output, const void* input, ma_uint32 frames) {
    const dsp::DenormalGuard denormals;
    auto* const self = static_cast<Impl*>(device->pUserData);
    const usize channels = self->channels();
    if (self->source != nullptr) {
        self->source->render(std::span<f32>(static_cast<f32*>(output), frames * channels), channels);
    } else if (input != nullptr) {
        self->sink->capture(std::span<const f32>(static_cast<const f32*>(input), frames * channels), channels);
    }
}

/// The device is a playback device when the program side is a source.
Result<std::unique_ptr<AudioDevice::Impl>> AudioDevice::Impl::open(const DeviceConfig& config, AudioSource* source,
                                                                   AudioSink* sink) {
    auto impl = std::make_unique<Impl>();
    impl->source = source;
    impl->sink = sink;

    ma_result result = init_context(config.backend, impl->context);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::unsupported, "No audio API is available: " + ma_text(result));
    }
    impl->context_ready = true;

    ma_device_config device_config =
        ma_device_config_init(source != nullptr ? ma_device_type_playback : ma_device_type_capture);
    const auto set_side = [&](auto& side) -> Result<void> {
        side.format = ma_format_f32;
        side.channels = config.channels;
        if (!config.device_id.empty()) {
            if (!decode_id(config.device_id, impl->device_id)) {
                return fail(ErrorCode::invalid_argument, "The device id is not valid");
            }
            side.pDeviceID = &impl->device_id;
        }
        return {};
    };
    if (Result<void> set = source != nullptr ? set_side(device_config.playback) : set_side(device_config.capture);
        !set.ok()) {
        return set.error();
    }
    device_config.sampleRate = config.sample_rate;
    device_config.periodSizeInFrames = config.period_frames;
    device_config.periods = config.periods;
    device_config.performanceProfile =
        config.latency == Latency::safe ? ma_performance_profile_conservative : ma_performance_profile_low_latency;
    device_config.dataCallback = &Impl::callback;
    device_config.pUserData = impl.get();

    result = ma_device_init(&impl->context, &device_config, &impl->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot open the audio device: " + ma_text(result));
    }
    impl->device_ready = true;
    return impl;
}

/// Asks miniaudio for the two lists, and copies one of them.
Result<std::vector<DeviceInfo>> list_devices(Backend backend, bool capture) {
    ma_context context{};
    ma_result result = init_context(backend, context);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::unsupported, "No audio API is available: " + ma_text(result));
    }
    ma_device_info* playback_infos = nullptr;
    ma_device_info* capture_infos = nullptr;
    ma_uint32 playback_count = 0;
    ma_uint32 capture_count = 0;
    result = ma_context_get_devices(&context, &playback_infos, &playback_count, &capture_infos, &capture_count);
    if (result != MA_SUCCESS) {
        ma_context_uninit(&context);
        return fail(ErrorCode::io, "Cannot list the audio devices: " + ma_text(result));
    }
    const std::span<const ma_device_info> infos(capture ? capture_infos : playback_infos,
                                                capture ? capture_count : playback_count);
    std::vector<DeviceInfo> devices;
    devices.reserve(infos.size());
    for (const ma_device_info& info : infos) {
        devices.push_back(DeviceInfo{encode_id(info.id), info.name, info.isDefault == MA_TRUE});
    }
    ma_context_uninit(&context);
    return devices;
}

/// Makes a device from its state.
AudioDevice::AudioDevice(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Stops and closes the device.
AudioDevice::~AudioDevice() = default;

/// Starts the audio thread.
Result<void> AudioDevice::start() {
    const ma_result result = ma_device_start(&impl_->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot start the audio device: " + ma_text(result));
    }
    return {};
}

/// Stops the audio thread.
Result<void> AudioDevice::stop() {
    const ma_result result = ma_device_stop(&impl_->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot stop the audio device: " + ma_text(result));
    }
    return {};
}

/// Tells if the device is started.
bool AudioDevice::running() const noexcept {
    return ma_device_is_started(&impl_->device) == MA_TRUE;
}

/// Gives the sample rate that the source gets.
u32 AudioDevice::sample_rate() const noexcept {
    return impl_->device.sampleRate;
}

/// Gives the channel count that the source gets.
u16 AudioDevice::channels() const noexcept {
    return static_cast<u16>(impl_->channels());
}

/// Gives the number of periods in the device buffer.
u32 AudioDevice::periods() const noexcept {
    return impl_->side().internalPeriods;
}

/// Gives the period of the device in frames.
u32 AudioDevice::period_frames() const noexcept {
    return impl_->side().internalPeriodSizeInFrames;
}

/// Gives the name of the audio API.
std::string AudioDevice::backend_name() const {
    return ma_get_backend_name(impl_->context.backend);
}

/// Gives the name of the device.
std::string AudioDevice::device_name() const {
    return impl_->side().name;
}

}  // namespace dc::audio

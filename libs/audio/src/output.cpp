// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/output.hpp>
#include <deckcast/dsp/denormal.hpp>

#include "miniaudio_config.hpp"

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
    std::size_t size = sizeof(ma_device_id);
    while (size > 1 && bytes[size - 1] == 0) {
        --size;
    }
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string text;
    text.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        text.push_back(digits[bytes[i] >> 4U]);
        text.push_back(digits[bytes[i] & 0x0FU]);
    }
    return text;
}

/// Gives the value of one hexadecimal digit, or -1 when the character is not a digit.
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Reads a device id from the text that encode_id() wrote. Gives false when the text is not valid.
bool decode_id(std::string_view text, ma_device_id& id) noexcept {
    std::memset(&id, 0, sizeof(id));
    if (text.size() % 2 != 0 || text.size() / 2 > sizeof(ma_device_id)) {
        return false;
    }
    auto* bytes = reinterpret_cast<unsigned char*>(&id);
    for (std::size_t i = 0; i < text.size() / 2; ++i) {
        const int high = hex_value(text[i * 2]);
        const int low = hex_value(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        bytes[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

}  // namespace

/// The miniaudio objects of an output. It does not move after it is made, because miniaudio keeps
/// pointers to it.
struct AudioOutput::Impl {
    ma_context context{};
    ma_device device{};
    ma_device_id device_id{};
    AudioSource* source{nullptr};
    bool context_ready{false};
    bool device_ready{false};

    /// Closes the device and the context.
    ~Impl() {
        if (device_ready) {
            ma_device_uninit(&device);
        }
        if (context_ready) {
            ma_context_uninit(&context);
        }
    }

    /// The miniaudio callback. It runs on the audio thread and calls the source, with denormal
    /// floats flushed to zero.
    static void callback(ma_device* device, void* output, const void* /*input*/, ma_uint32 frames) {
        const dsp::DenormalGuard denormals;
        auto* self = static_cast<Impl*>(device->pUserData);
        const std::size_t channels = device->playback.channels;
        self->source->render(std::span<float>(static_cast<float*>(output), frames * channels), channels);
    }
};

/// Opens a device for a source.
Result<std::unique_ptr<AudioOutput>> AudioOutput::open(const OutputConfig& config, AudioSource& source) {
    auto impl = std::make_unique<Impl>();
    impl->source = &source;

    ma_result result = init_context(config.backend, impl->context);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::unsupported, "No audio API is available: " + ma_text(result));
    }
    impl->context_ready = true;

    ma_device_config device_config = ma_device_config_init(ma_device_type_playback);
    device_config.playback.format = ma_format_f32;
    device_config.playback.channels = config.channels;
    device_config.sampleRate = config.sample_rate;
    device_config.periodSizeInFrames = config.period_frames;
    device_config.periods = config.periods;
    device_config.performanceProfile =
        config.latency == Latency::safe ? ma_performance_profile_conservative : ma_performance_profile_low_latency;
    device_config.dataCallback = &Impl::callback;
    device_config.pUserData = impl.get();
    if (!config.device_id.empty()) {
        if (!decode_id(config.device_id, impl->device_id)) {
            return fail(ErrorCode::invalid_argument, "The device id is not valid");
        }
        device_config.playback.pDeviceID = &impl->device_id;
    }

    result = ma_device_init(&impl->context, &device_config, &impl->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot open the playback device: " + ma_text(result));
    }
    impl->device_ready = true;
    return std::unique_ptr<AudioOutput>(new AudioOutput(std::move(impl)));
}

/// Makes an output from its state.
AudioOutput::AudioOutput(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Stops and closes the device.
AudioOutput::~AudioOutput() = default;

/// Starts the audio thread.
Result<void> AudioOutput::start() {
    const ma_result result = ma_device_start(&impl_->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot start the playback device: " + ma_text(result));
    }
    return {};
}

/// Stops the audio thread.
Result<void> AudioOutput::stop() {
    const ma_result result = ma_device_stop(&impl_->device);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::io, "Cannot stop the playback device: " + ma_text(result));
    }
    return {};
}

/// Tells if the device is started.
bool AudioOutput::running() const noexcept {
    return ma_device_is_started(&impl_->device) == MA_TRUE;
}

/// Gives the sample rate that the source gets.
std::uint32_t AudioOutput::sample_rate() const noexcept {
    return impl_->device.sampleRate;
}

/// Gives the channel count that the source gets.
std::uint16_t AudioOutput::channels() const noexcept {
    return static_cast<std::uint16_t>(impl_->device.playback.channels);
}

/// Gives the number of periods in the device buffer.
std::uint32_t AudioOutput::periods() const noexcept {
    return impl_->device.playback.internalPeriods;
}

/// Gives the period of the device in frames.
std::uint32_t AudioOutput::period_frames() const noexcept {
    return impl_->device.playback.internalPeriodSizeInFrames;
}

/// Gives the name of the audio API.
std::string AudioOutput::backend_name() const {
    return ma_get_backend_name(impl_->context.backend);
}

/// Gives the name of the device.
std::string AudioOutput::device_name() const {
    return impl_->device.playback.name;
}

/// Lists the playback devices of an audio API.
Result<std::vector<DeviceInfo>> list_playback_devices(Backend backend) {
    ma_context context{};
    ma_result result = init_context(backend, context);
    if (result != MA_SUCCESS) {
        return fail(ErrorCode::unsupported, "No audio API is available: " + ma_text(result));
    }
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    result = ma_context_get_devices(&context, &infos, &count, nullptr, nullptr);
    if (result != MA_SUCCESS) {
        ma_context_uninit(&context);
        return fail(ErrorCode::io, "Cannot list the playback devices: " + ma_text(result));
    }
    std::vector<DeviceInfo> devices;
    devices.reserve(count);
    for (ma_uint32 i = 0; i < count; ++i) {
        devices.push_back(DeviceInfo{encode_id(infos[i].id), infos[i].name, infos[i].isDefault == MA_TRUE});
    }
    ma_context_uninit(&context);
    return devices;
}

}  // namespace dc::audio

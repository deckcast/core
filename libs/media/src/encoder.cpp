// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/encoder.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <system_error>

#include "ffmpeg.hpp"

namespace dc::media {

using namespace detail;

namespace {

/// The FFmpeg names for one codec: the encoders to try, in order, and the muxer.
struct CodecNames {
    std::array<const char*, 2> encoders;
    const char* muxer;
    const char* extension;
    bool lossless;
};

/// Gives the FFmpeg names for a codec.
CodecNames names_of(Codec codec) noexcept {
    switch (codec) {
        case Codec::flac: return {{"flac", nullptr}, "flac", ".flac", true};
        case Codec::alac: return {{"alac", nullptr}, "ipod", ".m4a", true};
        case Codec::mp3: return {{"libmp3lame", nullptr}, "mp3", ".mp3", false};
        case Codec::aac: return {{"aac", nullptr}, "ipod", ".m4a", false};
        case Codec::opus: return {{"libopus", nullptr}, "ogg", ".opus", false};
        case Codec::vorbis: return {{"libvorbis", nullptr}, "ogg", ".ogg", false};
        case Codec::wav: return {{"pcm_s16le", nullptr}, "wav", ".wav", true};
    }
    return {{nullptr, nullptr}, nullptr, "", false};
}

/// Finds the encoder for a codec, or gives null.
const AVCodec* find_encoder(Codec codec) noexcept {
    for (const char* name : names_of(codec).encoders) {
        if (name != nullptr) {
            if (const AVCodec* c = avcodec_find_encoder_by_name(name)) {
                return c;
            }
        }
    }
    return nullptr;
}

/// Gives the sample formats that an encoder accepts, ending with AV_SAMPLE_FMT_NONE, or null when any is accepted.
const AVSampleFormat* supported_formats(const AVCodecContext* ctx, const AVCodec* codec) noexcept {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* list = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(ctx, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &list, &count) < 0) {
        return nullptr;
    }
    return static_cast<const AVSampleFormat*>(list);
#else
    static_cast<void>(ctx);
    return codec->sample_fmts;
#endif
}

/// Gives the sample rates that an encoder accepts, ending with 0, or null when any is accepted.
const int* supported_rates(const AVCodecContext* ctx, const AVCodec* codec) noexcept {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* list = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(ctx, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &list, &count) < 0) {
        return nullptr;
    }
    return static_cast<const int*>(list);
#else
    static_cast<void>(ctx);
    return codec->supported_samplerates;
#endif
}

/// Chooses the sample format: the first preferred format that the encoder accepts.
AVSampleFormat choose_format(const AVCodecContext* ctx, const AVCodec* codec, bool lossless, int bits) {
    const AVSampleFormat* accepted = supported_formats(ctx, codec);
    // Arrays with static storage: a std::initializer_list made in a ?: expression does not live long enough.
    static constexpr std::array<AVSampleFormat, 4> lossless_16{AV_SAMPLE_FMT_S16, AV_SAMPLE_FMT_S16P, AV_SAMPLE_FMT_S32,
                                                               AV_SAMPLE_FMT_S32P};
    static constexpr std::array<AVSampleFormat, 4> lossless_24{AV_SAMPLE_FMT_S32, AV_SAMPLE_FMT_S32P, AV_SAMPLE_FMT_S16,
                                                               AV_SAMPLE_FMT_S16P};
    static constexpr std::array<AVSampleFormat, 4> lossy{AV_SAMPLE_FMT_FLTP, AV_SAMPLE_FMT_FLT, AV_SAMPLE_FMT_S32P,
                                                         AV_SAMPLE_FMT_S16P};
    const std::array<AVSampleFormat, 4>& order = !lossless ? lossy : (bits > 16 ? lossless_24 : lossless_16);
    if (accepted == nullptr) {
        return order[0];
    }
    for (const AVSampleFormat want : order) {
        for (const AVSampleFormat* f = accepted; *f != AV_SAMPLE_FMT_NONE; ++f) {
            if (*f == want) {
                return want;
            }
        }
    }
    return accepted[0];
}

/// Chooses the sample rate: the input rate when the encoder accepts it, else the lowest higher rate,
/// else the highest rate.
int choose_rate(const AVCodecContext* ctx, const AVCodec* codec, int wanted) {
    const int* accepted = supported_rates(ctx, codec);
    if (accepted == nullptr || *accepted == 0) {
        return wanted;
    }
    int higher = 0;
    int highest = 0;
    for (const int* r = accepted; *r != 0; ++r) {
        if (*r == wanted) {
            return wanted;
        }
        if (*r > wanted && (higher == 0 || *r < higher)) {
            higher = *r;
        }
        highest = std::max(highest, *r);
    }
    return higher != 0 ? higher : highest;
}

}  // namespace

/// Gives the usual file extension of a codec.
const char* file_extension(Codec codec) noexcept {
    return names_of(codec).extension;
}

/// Tells if this FFmpeg build has an encoder for the codec.
bool has_encoder(Codec codec) noexcept {
    return find_encoder(codec) != nullptr;
}

/// Gives the version text of the FFmpeg libraries.
std::string ffmpeg_version() {
    return av_version_info();
}

/// The state of an encoder.
struct Encoder::Impl {
    OutputPtr format;
    CodecPtr codec;
    SwrPtr swr;
    FifoPtr fifo;
    FramePtr frame{av_frame_alloc()};
    PacketPtr packet{av_packet_alloc()};
    AVStream* stream{nullptr};
    std::filesystem::path target;
    std::filesystem::path temp;
    u16 in_channels{0};
    int frame_size{0};
    bool pad_last_frame{false};  // The encoder needs full frames, so the last frame gets silence.
    s64 next_pts{0};
    bool header_written{false};
    bool finished{false};

    /// Closes the file and removes it when the encoder did not finish.
    ~Impl() {
        if (format && !(format->oformat->flags & AVFMT_NOFILE)) {
            avio_closep(&format->pb);
        }
        if (!finished && !temp.empty()) {
            std::error_code ec;
            std::filesystem::remove(temp, ec);
        }
    }

    /// Sends one frame (or null to flush) to the encoder and writes the packets that come out.
    Result<void> encode(AVFrame* f) {
        int rc = avcodec_send_frame(codec.get(), f);
        if (rc < 0) {
            return av_fail(rc, "Cannot encode the audio");
        }
        for (;;) {
            rc = avcodec_receive_packet(codec.get(), packet.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return {};
            }
            if (rc < 0) {
                return av_fail(rc, "Cannot encode the audio");
            }
            av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            rc = av_interleaved_write_frame(format.get(), packet.get());
            if (rc < 0) {
                return av_fail(rc, "Cannot write the file");
            }
        }
    }

    /// Encodes whole frames from the FIFO. With final set, it also encodes the last part frame.
    Result<void> drain(bool final) {
        while (av_audio_fifo_size(fifo.get()) >= frame_size || (final && av_audio_fifo_size(fifo.get()) > 0)) {
            const int n = std::min(av_audio_fifo_size(fifo.get()), frame_size);
            av_frame_unref(frame.get());
            frame->nb_samples = pad_last_frame ? frame_size : n;
            frame->format = codec->sample_fmt;
            frame->sample_rate = codec->sample_rate;
            av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout);
            int rc = av_frame_get_buffer(frame.get(), 0);
            if (rc >= 0) {
                rc = av_audio_fifo_read(fifo.get(), reinterpret_cast<void**>(frame->data), n);
            }
            if (rc >= 0 && n < frame->nb_samples) {
                rc = av_samples_set_silence(frame->data, n, frame->nb_samples - n, frame->ch_layout.nb_channels,
                                            codec->sample_fmt);
            }
            if (rc < 0) {
                return av_fail(rc, "Cannot prepare an audio frame");
            }
            frame->pts = next_pts;
            next_pts += frame->nb_samples;
            auto r = encode(frame.get());
            if (!r) {
                return r;
            }
        }
        return {};
    }

    /// Resamples input (or flushes the resampler when input is empty) into the FIFO.
    Result<void> push(const f32* input, int frames) {
        const int out_max = swr_get_out_samples(swr.get(), frames);
        if (out_max <= 0) {
            return {};
        }
        u8** planes = nullptr;
        int rc = av_samples_alloc_array_and_samples(&planes, nullptr, codec->ch_layout.nb_channels, out_max,
                                                    codec->sample_fmt, 0);
        if (rc < 0) {
            return av_fail(rc, "Cannot allocate audio buffers");
        }
        const auto* in = reinterpret_cast<const u8*>(input);
        const int got = swr_convert(swr.get(), planes, out_max, input != nullptr ? &in : nullptr, frames);
        rc = got < 0 ? got : av_audio_fifo_write(fifo.get(), reinterpret_cast<void**>(planes), got);
        av_freep(&planes[0]);
        av_freep(&planes);
        if (rc < 0) {
            return av_fail(rc, "Cannot convert the audio");
        }
        return {};
    }
};

/// Makes an encoder from its state.
Encoder::Encoder(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Stops, and removes the part-written file when finish() was not called.
Encoder::~Encoder() = default;

/// Makes an encoder that writes to the file.
Result<std::unique_ptr<Encoder>> Encoder::create(const std::filesystem::path& file, const EncoderOptions& options) {
    if (options.channels == 0 || options.sample_rate == 0) {
        return fail(ErrorCode::invalid_argument, "The encoder needs a sample rate and at least one channel");
    }
    const CodecNames names = names_of(options.codec);
    const AVCodec* codec = find_encoder(options.codec);
    if (options.codec == Codec::wav && options.bits_per_sample > 16) {
        codec = avcodec_find_encoder_by_name("pcm_s24le");
    }
    if (codec == nullptr) {
        return fail(ErrorCode::unsupported, std::string("This FFmpeg build has no encoder for ") + names.extension);
    }
    auto impl = std::make_unique<Impl>();
    if (!impl->frame || !impl->packet) {
        return fail(ErrorCode::internal, "Out of memory for FFmpeg frames");
    }
    impl->target = file;
    impl->temp = file;
    impl->temp += ".tmp";
    impl->in_channels = options.channels;
    const std::string url = path_to_utf8(impl->temp);

    AVFormatContext* raw = nullptr;
    int rc = avformat_alloc_output_context2(&raw, nullptr, names.muxer, url.c_str());
    if (rc < 0) {
        return av_fail(rc, "Cannot make the output container");
    }
    impl->format.reset(raw);

    impl->codec.reset(avcodec_alloc_context3(codec));
    if (!impl->codec) {
        return fail(ErrorCode::internal, "Out of memory for the FFmpeg encoder");
    }
    AVCodecContext* ctx = impl->codec.get();
    av_channel_layout_default(&ctx->ch_layout, options.channels);
    ctx->sample_fmt = choose_format(ctx, codec, names.lossless, options.bits_per_sample);
    ctx->sample_rate = choose_rate(ctx, codec, static_cast<int>(options.sample_rate));
    ctx->time_base = AVRational{1, ctx->sample_rate};
    if (names.lossless && options.bits_per_sample > 16 &&
        (ctx->sample_fmt == AV_SAMPLE_FMT_S32 || ctx->sample_fmt == AV_SAMPLE_FMT_S32P)) {
        ctx->bits_per_raw_sample = 24;
    }
    if (!names.lossless && options.bit_rate > 0) {
        ctx->bit_rate = options.bit_rate;
    }
    if (options.compression_level >= 0) {
        ctx->compression_level = options.compression_level;
    }
    if (impl->format->oformat->flags & AVFMT_GLOBALHEADER) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    rc = avcodec_open2(ctx, codec, nullptr);
    if (rc < 0) {
        return av_fail(rc, "Cannot open the encoder");
    }
    const bool variable = (codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) != 0;
    impl->frame_size = (ctx->frame_size > 0 && !variable) ? ctx->frame_size : 4096;
    impl->pad_last_frame = ctx->frame_size > 0 && !variable && !(codec->capabilities & AV_CODEC_CAP_SMALL_LAST_FRAME);

    impl->stream = avformat_new_stream(impl->format.get(), nullptr);
    if (impl->stream == nullptr) {
        return fail(ErrorCode::internal, "Cannot add the audio stream");
    }
    impl->stream->time_base = ctx->time_base;
    rc = avcodec_parameters_from_context(impl->stream->codecpar, ctx);
    if (rc < 0) {
        return av_fail(rc, "Cannot set the stream parameters");
    }
    for (const auto& [key, value] : options.tags) {
        av_dict_set(&impl->format->metadata, key.c_str(), value.c_str(), 0);
    }

    AVChannelLayout in_layout{};
    av_channel_layout_default(&in_layout, options.channels);
    SwrContext* swr = nullptr;
    rc = swr_alloc_set_opts2(&swr, &ctx->ch_layout, ctx->sample_fmt, ctx->sample_rate, &in_layout, AV_SAMPLE_FMT_FLT,
                             static_cast<int>(options.sample_rate), 0, nullptr);
    av_channel_layout_uninit(&in_layout);
    impl->swr.reset(swr);
    if (rc >= 0) {
        rc = swr_init(impl->swr.get());
    }
    if (rc < 0) {
        return av_fail(rc, "Cannot make the resampler");
    }
    impl->fifo.reset(av_audio_fifo_alloc(ctx->sample_fmt, ctx->ch_layout.nb_channels, impl->frame_size));
    if (!impl->fifo) {
        return fail(ErrorCode::internal, "Out of memory for the audio FIFO");
    }

    if (!(impl->format->oformat->flags & AVFMT_NOFILE)) {
        rc = avio_open(&impl->format->pb, url.c_str(), AVIO_FLAG_WRITE);
        if (rc < 0) {
            return av_fail(rc, "Cannot create " + url);
        }
    }
    AVDictionary* settings = nullptr;
    if (options.codec == Codec::wav) {
        av_dict_set(&settings, "rf64", "auto", 0);
    }
    rc = avformat_write_header(impl->format.get(), &settings);
    av_dict_free(&settings);
    if (rc < 0) {
        return av_fail(rc, "Cannot write the file header");
    }
    impl->header_written = true;
    return std::unique_ptr<Encoder>(new Encoder(std::move(impl)));
}

/// Encodes interleaved float samples.
Result<void> Encoder::write(std::span<const f32> interleaved) {
    Impl& s = *impl_;
    if (s.finished) {
        return fail(ErrorCode::invalid_argument, "The encoder is finished");
    }
    const usize frames = interleaved.size() / s.in_channels;
    constexpr usize chunk = 1 << 16;  // Convert in chunks, so the buffers stay small.
    for (usize done = 0; done < frames; done += chunk) {
        const usize n = std::min(chunk, frames - done);
        auto r = s.push(interleaved.data() + done * s.in_channels, static_cast<int>(n));
        if (!r) {
            return r;
        }
        r = s.drain(false);
        if (!r) {
            return r;
        }
    }
    return {};
}

/// Encodes the remaining audio, writes the end of the file and moves it to its name.
Result<void> Encoder::finish() {
    Impl& s = *impl_;
    if (s.finished) {
        return {};
    }
    auto r = s.push(nullptr, 0);
    if (r) {
        r = s.drain(true);
    }
    if (r) {
        r = s.encode(nullptr);
    }
    if (!r) {
        return r;
    }
    int rc = av_write_trailer(s.format.get());
    if (rc < 0) {
        return av_fail(rc, "Cannot write the end of the file");
    }
    if (!(s.format->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&s.format->pb);
    }
    std::error_code ec;
    std::filesystem::rename(s.temp, s.target, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot replace " + path_to_utf8(s.target));
    }
    s.finished = true;
    return {};
}

/// Encodes audio that is in memory to a file.
Result<void> encode_file(const std::filesystem::path& file, const formats::PcmAudio& audio, EncoderOptions options) {
    options.sample_rate = audio.sample_rate;
    options.channels = audio.channels;
    auto encoder = Encoder::create(file, options);
    if (!encoder) {
        return encoder.error();
    }
    auto r = encoder.value()->write(audio.samples);
    if (!r) {
        return r;
    }
    return encoder.value()->finish();
}

}  // namespace dc::media

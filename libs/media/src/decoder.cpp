// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/decoder.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cmath>

#include "ffmpeg.hpp"

namespace dc::media {

using namespace detail;

/// The state of a decoder.
struct Decoder::Impl {
    InputPtr format;
    CodecPtr codec;
    SwrPtr swr;
    FramePtr frame{av_frame_alloc()};
    PacketPtr packet{av_packet_alloc()};
    int stream_index{-1};
    MediaInfo info;
    std::uint32_t out_rate{0};
    std::uint16_t out_channels{0};
    AVChannelLayout out_layout{};

    // The input format that the resampler was made for.
    int swr_format{-1};
    int swr_rate{0};
    AVChannelLayout swr_layout{};

    std::vector<float> pending;      // Converted samples that read() has not given yet.
    std::size_t pending_offset{0};   // The first sample in pending that read() has not given.
    std::int64_t position{0};        // The output frame of the next sample that read() gives.
    std::int64_t discard_until{-1};  // After a seek: drop output frames before this frame.
    bool packets_done{false};        // The demuxer is at the end and the decoder has its flush packet.
    bool decoder_done{false};        // The decoder gave all its frames.
    bool resampler_flushed{false};   // The resampler gave its last samples.

    /// Releases the channel layouts.
    ~Impl() {
        av_channel_layout_uninit(&out_layout);
        av_channel_layout_uninit(&swr_layout);
    }

    /// Makes the resampler again when the frame format is different from the last one.
    Result<void> prepare_resampler(const AVFrame& f) {
        if (swr && swr_format == f.format && swr_rate == f.sample_rate &&
            av_channel_layout_compare(&swr_layout, &f.ch_layout) == 0) {
            return {};
        }
        SwrContext* raw = nullptr;
        int rc = swr_alloc_set_opts2(&raw, &out_layout, AV_SAMPLE_FMT_FLT, static_cast<int>(out_rate), &f.ch_layout,
                                     static_cast<AVSampleFormat>(f.format), f.sample_rate, 0, nullptr);
        swr.reset(raw);
        if (rc >= 0) {
            rc = swr_init(swr.get());
        }
        if (rc < 0) {
            return av_fail(rc, "Cannot make the resampler");
        }
        swr_format = f.format;
        swr_rate = f.sample_rate;
        av_channel_layout_uninit(&swr_layout);
        av_channel_layout_copy(&swr_layout, &f.ch_layout);
        return {};
    }

    /// Converts samples into pending. frame is null to flush the resampler.
    Result<void> convert(const AVFrame* f) {
        if (!swr) {
            return {};
        }
        const int in_count = f != nullptr ? f->nb_samples : 0;
        const int out_max = swr_get_out_samples(swr.get(), in_count);
        if (out_max <= 0) {
            return {};
        }
        // Drop the samples that read() gave, so pending does not grow without limit.
        if (pending_offset > 0) {
            pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(pending_offset));
            pending_offset = 0;
        }
        const std::size_t old_size = pending.size();
        pending.resize(old_size + static_cast<std::size_t>(out_max) * out_channels);
        auto* out = reinterpret_cast<std::uint8_t*>(pending.data() + old_size);
        const int got =
            swr_convert(swr.get(), &out, out_max,
                        f != nullptr ? const_cast<const std::uint8_t**>(f->extended_data) : nullptr, in_count);
        if (got < 0) {
            pending.resize(old_size);
            return av_fail(got, "Cannot resample the audio");
        }
        pending.resize(old_size + static_cast<std::size_t>(got) * out_channels);
        return {};
    }

    /// Gives the output frame where a decoded frame starts, or -1 when the frame has no timestamp.
    std::int64_t frame_start(const AVFrame& f) const {
        if (f.best_effort_timestamp == AV_NOPTS_VALUE) {
            return -1;
        }
        const AVStream* st = format->streams[stream_index];
        const std::int64_t start = st->start_time == AV_NOPTS_VALUE ? 0 : st->start_time;
        return av_rescale_q(f.best_effort_timestamp - start, st->time_base, AVRational{1, static_cast<int>(out_rate)});
    }

    /// Decodes until pending has samples, or the end. Returns false at the end.
    Result<bool> fill() {
        while (pending.size() == pending_offset) {
            if (resampler_flushed) {
                return false;
            }
            if (decoder_done) {
                auto r = convert(nullptr);
                if (!r) {
                    return r.error();
                }
                resampler_flushed = true;
                continue;
            }
            int rc = avcodec_receive_frame(codec.get(), frame.get());
            if (rc == 0) {
                auto prepared = prepare_resampler(*frame);
                if (!prepared) {
                    return prepared.error();
                }
                const std::int64_t start = frame_start(*frame);
                const std::size_t before = pending.size() - pending_offset;
                auto r = convert(frame.get());
                av_frame_unref(frame.get());
                if (!r) {
                    return r.error();
                }
                if (discard_until >= 0) {
                    // After a seek, drop the samples before the target. The first frame gives the start.
                    const std::int64_t first = start >= 0 ? start : position;
                    const std::size_t produced = (pending.size() - pending_offset - before) / out_channels;
                    const std::int64_t drop =
                        std::clamp<std::int64_t>(discard_until - first, 0, static_cast<std::int64_t>(produced));
                    pending_offset += static_cast<std::size_t>(drop) * out_channels;
                    position = first + drop;
                    if (first + static_cast<std::int64_t>(produced) > discard_until) {
                        discard_until = -1;
                    }
                }
                continue;
            }
            if (rc == AVERROR_EOF) {
                decoder_done = true;
                continue;
            }
            if (rc != AVERROR(EAGAIN)) {
                return av_fail(rc, "Cannot decode the audio");
            }
            if (packets_done) {
                return av_fail(rc, "The decoder wants data after the end");
            }
            rc = av_read_frame(format.get(), packet.get());
            if (rc == AVERROR_EOF) {
                packets_done = true;
                rc = avcodec_send_packet(codec.get(), nullptr);
            } else if (rc < 0) {
                return av_fail(rc, "Cannot read the file");
            } else {
                if (packet->stream_index == stream_index) {
                    rc = avcodec_send_packet(codec.get(), packet.get());
                    if (rc == AVERROR_INVALIDDATA) {
                        rc = 0;  // Skip a damaged packet, as players do.
                    }
                }
                av_packet_unref(packet.get());
            }
            if (rc < 0 && rc != AVERROR(EAGAIN)) {
                return av_fail(rc, "Cannot decode the audio");
            }
        }
        return true;
    }
};

/// Makes a decoder from its state.
Decoder::Decoder(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Closes the file.
Decoder::~Decoder() = default;

/// Opens a file and its decoder.
Result<std::unique_ptr<Decoder>> Decoder::open(const std::filesystem::path& file, DecoderOptions options) {
    auto impl = std::make_unique<Impl>();
    if (!impl->frame || !impl->packet) {
        return fail(ErrorCode::internal, "Out of memory for FFmpeg frames");
    }
    const std::string url = path_to_utf8(file);  // FFmpeg takes UTF-8 file names on all platforms.
    AVFormatContext* raw = nullptr;
    int rc = avformat_open_input(&raw, url.c_str(), nullptr, nullptr);
    if (rc < 0) {
        return av_fail(rc, "Cannot open " + url);
    }
    impl->format.reset(raw);
    rc = avformat_find_stream_info(impl->format.get(), nullptr);
    if (rc < 0) {
        return av_fail(rc, "Cannot read the streams of " + url);
    }
    const AVCodec* codec = nullptr;
    rc = av_find_best_stream(impl->format.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (rc < 0) {
        return av_fail(rc, "No audio stream in " + url);
    }
    impl->stream_index = rc;
    AVStream* stream = impl->format->streams[rc];
    impl->codec.reset(avcodec_alloc_context3(codec));
    if (!impl->codec) {
        return fail(ErrorCode::internal, "Out of memory for the FFmpeg decoder");
    }
    rc = avcodec_parameters_to_context(impl->codec.get(), stream->codecpar);
    if (rc >= 0) {
        impl->codec->pkt_timebase = stream->time_base;
        rc = avcodec_open2(impl->codec.get(), codec, nullptr);
    }
    if (rc < 0) {
        return av_fail(rc, "Cannot open the decoder for " + url);
    }
    // Discard the other streams, for example cover art.
    for (unsigned i = 0; i < impl->format->nb_streams; ++i) {
        if (static_cast<int>(i) != impl->stream_index) {
            impl->format->streams[i]->discard = AVDISCARD_ALL;
        }
    }

    MediaInfo& info = impl->info;
    info.container = impl->format->iformat->name;
    info.codec = avcodec_get_name(stream->codecpar->codec_id);
    info.sample_rate = static_cast<std::uint32_t>(impl->codec->sample_rate);
    info.channels = static_cast<std::uint16_t>(impl->codec->ch_layout.nb_channels);
    info.bit_rate = impl->codec->bit_rate > 0 ? impl->codec->bit_rate : impl->format->bit_rate;
    if (stream->duration != AV_NOPTS_VALUE) {
        info.duration_s = static_cast<double>(stream->duration) * av_q2d(stream->time_base);
    } else if (impl->format->duration != AV_NOPTS_VALUE) {
        info.duration_s = static_cast<double>(impl->format->duration) / AV_TIME_BASE;
    }
    for (const AVDictionary* dict : {static_cast<const AVDictionary*>(impl->format->metadata),
                                     static_cast<const AVDictionary*>(stream->metadata)}) {
        const AVDictionaryEntry* tag = nullptr;
        while ((tag = av_dict_iterate(dict, tag)) != nullptr) {
            info.tags.emplace_back(tag->key, tag->value);
        }
    }
    if (info.sample_rate == 0 || info.channels == 0) {
        return fail(ErrorCode::parse, "The audio stream of " + url + " has no sample rate or no channels");
    }

    impl->out_rate = options.sample_rate != 0 ? options.sample_rate : info.sample_rate;
    impl->out_channels = options.channels != 0 ? options.channels : info.channels;
    if (impl->out_channels == info.channels && impl->codec->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_copy(&impl->out_layout, &impl->codec->ch_layout);
    } else {
        av_channel_layout_default(&impl->out_layout, impl->out_channels);
    }
    return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
}

/// Gives what the decoder found in the file.
const MediaInfo& Decoder::info() const noexcept {
    return impl_->info;
}

/// Gives the sample rate of the output.
std::uint32_t Decoder::sample_rate() const noexcept {
    return impl_->out_rate;
}

/// Gives the channel count of the output.
std::uint16_t Decoder::channels() const noexcept {
    return impl_->out_channels;
}

/// Gives the position of the next frame that read() gives.
std::int64_t Decoder::position() const noexcept {
    return impl_->position;
}

/// Decodes into interleaved float samples.
Result<std::size_t> Decoder::read(std::span<float> interleaved) {
    Impl& s = *impl_;
    const std::size_t want = interleaved.size() / s.out_channels;
    std::size_t done = 0;
    while (done < want) {
        auto more = s.fill();
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            break;
        }
        const std::size_t available = (s.pending.size() - s.pending_offset) / s.out_channels;
        const std::size_t n = std::min(available, want - done);
        std::copy_n(s.pending.begin() + static_cast<std::ptrdiff_t>(s.pending_offset), n * s.out_channels,
                    interleaved.begin() + static_cast<std::ptrdiff_t>(done * s.out_channels));
        s.pending_offset += n * s.out_channels;
        s.position += static_cast<std::int64_t>(n);
        done += n;
    }
    return done;
}

/// Moves to a position, in output frames.
Result<void> Decoder::seek(std::int64_t frame) {
    Impl& s = *impl_;
    frame = std::max<std::int64_t>(frame, 0);
    const AVStream* st = s.format->streams[s.stream_index];
    const std::int64_t start = st->start_time == AV_NOPTS_VALUE ? 0 : st->start_time;
    const std::int64_t ts = start + av_rescale_q(frame, AVRational{1, static_cast<int>(s.out_rate)}, st->time_base);
    int rc = av_seek_frame(s.format.get(), s.stream_index, ts, AVSEEK_FLAG_BACKWARD);
    if (rc < 0) {
        // Some formats can only seek by byte or from the start; try the generic seek.
        rc = avformat_seek_file(s.format.get(), s.stream_index, INT64_MIN, ts, ts, 0);
    }
    if (rc < 0) {
        return av_fail(rc, "Cannot seek");
    }
    avcodec_flush_buffers(s.codec.get());
    s.swr.reset();  // The resampler holds samples from before the seek.
    s.pending.clear();
    s.pending_offset = 0;
    s.packets_done = false;
    s.decoder_done = false;
    s.resampler_flushed = false;
    s.discard_until = frame;
    s.position = frame;
    return {};
}

/// Decodes a whole file into memory.
Result<formats::PcmAudio> decode_file(const std::filesystem::path& file, DecoderOptions options) {
    auto decoder = Decoder::open(file, options);
    if (!decoder) {
        return decoder.error();
    }
    Decoder& d = *decoder.value();
    formats::PcmAudio audio;
    audio.sample_rate = d.sample_rate();
    audio.channels = d.channels();
    audio.source_format = formats::SampleFormat::float32;
    if (d.info().duration_s) {
        audio.samples.reserve(static_cast<std::size_t>(*d.info().duration_s * audio.sample_rate + 1.0) *
                              audio.channels);
    }
    std::vector<float> block(4096 * static_cast<std::size_t>(audio.channels));
    for (;;) {
        auto n = d.read(block);
        if (!n) {
            return n.error();
        }
        if (n.value() == 0) {
            break;
        }
        audio.samples.insert(audio.samples.end(), block.begin(),
                             block.begin() + static_cast<std::ptrdiff_t>(n.value() * audio.channels));
    }
    return audio;
}

}  // namespace dc::media

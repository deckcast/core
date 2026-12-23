// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>

#include "ffmpeg.hpp"

extern "C" {
#include <libswscale/swscale.h>
}

namespace dc::media {

using namespace detail;

namespace {

/// What a disc asks of its streams.
struct DiscProfile {
    const char* muxer;       ///< The FFmpeg muxer.
    AVCodecID video;         ///< The video codec.
    AVCodecID audio;         ///< The audio codec.
    AVSampleFormat samples;  ///< The sample format of the audio encoder.
    u32 width;               ///< The frame width.
    u32 ntsc_height;         ///< The frame height for NTSC.
    u32 pal_height;          ///< The frame height for PAL.
    int audio_rate;          ///< The sample rate in Hz.
    int pack_size;           ///< The size of a pack in bytes.
    int mux_rate;            ///< The multiplex rate in bit/s.
    int video_buffer;        ///< The video buffer in bits.
    bool constant_rate;      ///< The video has one rate, with padding.
    DvdVideoFormat usual;    ///< The usual rates.
    u32 min_video;           ///< The lowest video rate in kbit/s.
    u32 max_video;           ///< The highest video rate in kbit/s, also for a moment.
    u32 min_audio;           ///< The lowest audio rate in kbit/s.
    u32 max_audio;           ///< The highest audio rate in kbit/s.
    u32 max_total;           ///< The highest rate of video and audio together in kbit/s.
};

/// DVD-Video: the limit of 9.8 Mbit/s, a video buffer of 224 KiB and a multiplex rate of 10.08 Mbit/s.
constexpr DiscProfile kDvdProfile{"dvd",
                                  AV_CODEC_ID_MPEG2VIDEO,
                                  AV_CODEC_ID_AC3,
                                  AV_SAMPLE_FMT_FLTP,
                                  720,
                                  480,
                                  576,
                                  48000,
                                  2048,
                                  10080000,
                                  224 * 1024 * 8,
                                  false,
                                  {TvSystem::ntsc, false, 6000, 192, VideoDisc::dvd},
                                  1000,
                                  9000,
                                  96,
                                  448,
                                  9800};
/// Video CD: one video rate and one audio rate, a video buffer of 40 KiB, and 75 sectors of 2352 bytes a second.
constexpr DiscProfile kVideoCdProfile{"vcd",
                                      AV_CODEC_ID_MPEG1VIDEO,
                                      AV_CODEC_ID_MP2,
                                      AV_SAMPLE_FMT_S16,
                                      352,
                                      240,
                                      288,
                                      44100,
                                      2324,
                                      75 * 2352 * 8,
                                      40 * 1024 * 8,
                                      true,
                                      {TvSystem::ntsc, false, 1150, 224, VideoDisc::video_cd},
                                      1150,
                                      1150,
                                      224,
                                      224,
                                      1374};
/// Super Video CD: 150 packs of 2324 bytes a second, and a video buffer of 224 KiB.
constexpr DiscProfile kSuperVideoCdProfile{"svcd",
                                           AV_CODEC_ID_MPEG2VIDEO,
                                           AV_CODEC_ID_MP2,
                                           AV_SAMPLE_FMT_S16,
                                           480,
                                           480,
                                           576,
                                           44100,
                                           2324,
                                           150 * 2324 * 8,
                                           224 * 1024 * 8,
                                           false,
                                           {TvSystem::ntsc, false, 2200, 224, VideoDisc::super_video_cd},
                                           500,
                                           2600,
                                           64,
                                           384,
                                           2740};

/// Gives the profile of a disc.
constexpr const DiscProfile& profile_of(VideoDisc disc) noexcept {
    return disc == VideoDisc::dvd ? kDvdProfile : disc == VideoDisc::video_cd ? kVideoCdProfile : kSuperVideoCdProfile;
}

/// Frees a scaler.
struct SwsFreer {
    /// Frees the scaler.
    void operator()(SwsContext* p) const noexcept { sws_freeContext(p); }
};
using SwsPtr = std::unique_ptr<SwsContext, SwsFreer>;

/// Gives the display shape of the frame: 4:3 or 16:9.
AVRational display_aspect(const DvdVideoFormat& format) noexcept {
    return format.widescreen && format.disc != VideoDisc::video_cd ? AVRational{16, 9} : AVRational{4, 3};
}

/// Gives the pixel shape (width / height of one pixel) that makes the frame show at its display shape.
AVRational pixel_aspect(FrameSize size, const DvdVideoFormat& format) noexcept {
    const AVRational shape = display_aspect(format);
    AVRational r{0, 1};
    av_reduce(&r.num, &r.den, shape.num * static_cast<s64>(size.height), shape.den * static_cast<s64>(size.width),
              1 << 16);
    return r;
}

/// Gives the frame rate of the TV system.
AVRational frame_rate(TvSystem system) noexcept {
    return system == TvSystem::ntsc ? AVRational{30000, 1001} : AVRational{25, 1};
}

/// Gives the number of audio samples (one channel) from the start to the end of a frame count.
s64 samples_for_frames(s64 frames, const DvdVideoFormat& format) noexcept {
    return frames * dvd_frame_ticks(format.system) * profile_of(format.disc).audio_rate / kDvdTicksPerSecond;
}

/// Makes the stopped error.
Error stopped() {
    return fail(ErrorCode::conflict, "The encode was stopped");
}

/// Makes a black RGB picture of a size.
RgbFrame black_frame(FrameSize size) {
    RgbFrame f;
    f.width = size.width;
    f.height = size.height;
    f.pixels.assign(static_cast<usize>(f.width) * f.height * 3, 0);
    return f;
}

/// Gives the place of a picture with square pixels in a frame of a size that shows with a shape.
FrameArea fit_area(u32 picture_width, u32 picture_height, FrameSize frame, f64 screen) noexcept {
    if (picture_width == 0 || picture_height == 0) {
        return {0, 0, 0, 0};
    }
    const f64 shape = static_cast<f64>(picture_width) / static_cast<f64>(picture_height);
    u32 w = frame.width;
    u32 h = frame.height;
    if (shape > screen) {
        h = static_cast<u32>(std::lround(static_cast<f64>(frame.height) * screen / shape));
    } else {
        w = static_cast<u32>(std::lround(static_cast<f64>(frame.width) * shape / screen));
    }
    // The sizes are even, because the video stores colour at half the size.
    w = std::max<u32>(2, std::min(frame.width, w & ~1U));
    h = std::max<u32>(2, std::min(frame.height, h & ~1U));
    return {((frame.width - w) / 2) & ~1U, ((frame.height - h) / 2) & ~1U, w, h};
}

/// Scales an image of any pixel format into a frame of a size with black bars, as RGB. display_width and
/// display_height give the shape of the source on a screen (its pixels can be not square).
Result<RgbFrame> fit_into_size(SwsPtr& sws, const u8* const* data, const int* linesize, int width, int height,
                               AVPixelFormat format, u32 display_width, u32 display_height, FrameSize size,
                               f64 screen) {
    const FrameArea area = fit_area(display_width, display_height, size, screen);
    RgbFrame out = black_frame(size);
    if (area.width == 0 || area.height == 0) {
        return out;
    }
    sws.reset(sws_getCachedContext(sws.release(), width, height, format, static_cast<int>(area.width),
                                   static_cast<int>(area.height), AV_PIX_FMT_RGB24, SWS_BICUBIC, nullptr, nullptr,
                                   nullptr));
    if (!sws) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot scale this picture");
    }
    u8* dst[4] = {out.pixels.data() + (static_cast<usize>(area.y) * out.width + area.x) * 3, nullptr, nullptr, nullptr};
    const int dst_linesize[4] = {static_cast<int>(out.width * 3), 0, 0, 0};
    sws_scale(sws.get(), data, linesize, 0, height, dst, dst_linesize);
    return out;
}

/// Scales an image into the frame of a disc format.
Result<RgbFrame> fit_into_frame(SwsPtr& sws, const u8* const* data, const int* linesize, int width, int height,
                                AVPixelFormat pixels, u32 display_width, u32 display_height,
                                const DvdVideoFormat& format) {
    return fit_into_size(sws, data, linesize, width, height, pixels, display_width, display_height,
                         disc_frame_size(format), av_q2d(display_aspect(format)));
}

/// Scales an RGB picture with square pixels into a frame of a size.
Result<RgbFrame> fit_rgb(SwsPtr& sws, const RgbFrame& picture, FrameSize size, f64 screen) {
    const u8* data[4] = {picture.pixels.data(), nullptr, nullptr, nullptr};
    const int linesize[4] = {static_cast<int>(picture.width * 3), 0, 0, 0};
    return fit_into_size(sws, data, linesize, static_cast<int>(picture.width), static_cast<int>(picture.height),
                         AV_PIX_FMT_RGB24, picture.width, picture.height, size, screen);
}

/// Scales an RGB picture with square pixels into the frame of a disc format.
Result<RgbFrame> fit_rgb(SwsPtr& sws, const RgbFrame& picture, const DvdVideoFormat& format) {
    return fit_rgb(sws, picture, disc_frame_size(format), av_q2d(display_aspect(format)));
}

/// Converts an RGB picture into the planes of a YUV 4:2:0 frame of the same size.
Result<void> to_yuv_frame(SwsPtr& sws, const RgbFrame& picture, AVFrame* yuv) {
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    sws.reset(sws_getCachedContext(sws.release(), w, h, AV_PIX_FMT_RGB24, w, h, AV_PIX_FMT_YUV420P, SWS_BICUBIC,
                                   nullptr, nullptr, nullptr));
    if (!sws) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot convert RGB to YUV");
    }
    if (const int rc = av_frame_make_writable(yuv); rc < 0) {
        return av_fail(rc, "FFmpeg frame");
    }
    const u8* src[4] = {picture.pixels.data(), nullptr, nullptr, nullptr};
    const int src_linesize[4] = {w * 3, 0, 0, 0};
    sws_scale(sws.get(), src, src_linesize, 0, h, yuv->data, yuv->linesize);
    return {};
}

/// Mixes two pictures of the same size: t = 0 gives a and t = 1 gives b.
RgbFrame blend(const RgbFrame& a, const RgbFrame& b, f64 t) {
    RgbFrame out = a;
    const u32 w = static_cast<u32>(std::lround(std::clamp(t, 0.0, 1.0) * 256.0));
    for (usize i = 0; i < out.pixels.size(); ++i) {
        out.pixels[i] = static_cast<u8>((a.pixels[i] * (256 - w) + b.pixels[i] * w + 128) >> 8);
    }
    return out;
}

/// Gives the sound of a title: the clip sound, the music or silence. Each source gives silence after its end.
class AudioFeed {
public:
    /// Lets derived feeds be deleted through the base.
    virtual ~AudioFeed() = default;
    /// Fills the samples (stereo, interleaved, at the audio rate of the disc).
    [[nodiscard]] virtual Result<void> read(std::span<f32> stereo) = 0;
};

/// Gives silence.
class SilenceFeed final : public AudioFeed {
public:
    /// Fills with zeros.
    Result<void> read(std::span<f32> stereo) override {
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        return {};
    }
};

/// Gives the sound of a file through the audio Decoder, then silence.
class FileFeed final : public AudioFeed {
public:
    /// Keeps the open decoder.
    explicit FileFeed(std::unique_ptr<Decoder> decoder) : decoder_(std::move(decoder)) {}
    /// Reads from the decoder until the span is full or the file ends.
    Result<void> read(std::span<f32> stereo) override {
        usize filled = 0;
        while (!ended_ && filled < stereo.size()) {
            auto got = decoder_->read(stereo.subspan(filled));
            if (!got.ok()) {
                return got.error();
            }
            if (got.value() == 0) {
                ended_ = true;
                break;
            }
            filled += got.value() * 2;
        }
        std::fill(stereo.begin() + static_cast<std::ptrdiff_t>(filled), stereo.end(), 0.0f);
        return {};
    }

private:
    std::unique_ptr<Decoder> decoder_;
    bool ended_{false};
};

/// Opens the sound of a file from a time in ticks at a sample rate, or silence when the file has no sound.
std::unique_ptr<AudioFeed> open_feed(const std::filesystem::path& file, s64 start, VideoDisc disc) {
    const u32 rate = disc_audio_rate(disc);
    auto decoder = Decoder::open(file, DecoderOptions{rate, 2});
    if (!decoder.ok()) {
        return std::make_unique<SilenceFeed>();
    }
    if (start > 0) {
        (void)decoder.value()->seek(start * static_cast<s64>(rate) / kDvdTicksPerSecond);
    }
    return std::make_unique<FileFeed>(std::move(decoder).value());
}

}  // namespace

/// Takes the usual rates of the profile.
DvdVideoFormat disc_video_format(VideoDisc disc, TvSystem system) noexcept {
    DvdVideoFormat format = profile_of(disc).usual;
    format.system = system;
    return format;
}

/// Takes the size of the profile for the TV system.
FrameSize disc_frame_size(const DvdVideoFormat& format) noexcept {
    const DiscProfile& profile = profile_of(format.disc);
    return {profile.width, format.system == TvSystem::ntsc ? profile.ntsc_height : profile.pal_height};
}

/// Takes the audio rate of the profile.
u32 disc_audio_rate(VideoDisc disc) noexcept {
    return static_cast<u32>(profile_of(disc).audio_rate);
}

/// Fits the picture into the DVD frame.
FrameArea fit_picture(u32 picture_width, u32 picture_height, TvSystem system, bool widescreen) noexcept {
    DvdVideoFormat format;
    format.system = system;
    format.widescreen = widescreen;
    return fit_picture(picture_width, picture_height, format);
}

/// Fits the shape of the picture on the TV into the frame and makes the sizes even.
FrameArea fit_picture(u32 picture_width, u32 picture_height, const DvdVideoFormat& format) noexcept {
    return fit_area(picture_width, picture_height, disc_frame_size(format), av_q2d(display_aspect(format)));
}

/// The encoders, the muxer and the counters of a writer.
struct DvdStreamWriter::Impl {
    DvdVideoFormat format;
    std::string url;
    OutputPtr output;
    CodecPtr video;
    CodecPtr audio;
    AVStream* video_stream{nullptr};
    AVStream* audio_stream{nullptr};
    FramePtr yuv;
    FramePtr pcm;
    PacketPtr packet;
    SwsPtr to_yuv;
    SwsPtr fit;
    std::vector<f32> pending;  ///< Audio that waits for a whole audio frame, interleaved.
    s64 frames{0};
    s64 audio_samples{0};
    bool opened_io{false};
    bool finished{false};

    /// Gives the packets of an encoder to the muxer.
    Result<void> drain(AVCodecContext* codec, AVStream* stream) {
        for (;;) {
            const int rc = avcodec_receive_packet(codec, packet.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return {};
            }
            if (rc < 0) {
                return av_fail(rc, "The DVD encoder failed");
            }
            av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            const int wrc = av_interleaved_write_frame(output.get(), packet.get());
            if (wrc < 0) {
                return av_fail(wrc, "Cannot write " + url);
            }
        }
    }

    /// Copies the first samples of the pending audio into the audio frame, in the sample format of the encoder.
    void put_samples(usize count) {
        if (audio->sample_fmt == AV_SAMPLE_FMT_FLTP) {
            auto* left = reinterpret_cast<f32*>(pcm->data[0]);
            auto* right = reinterpret_cast<f32*>(pcm->data[1]);
            for (usize i = 0; i < count; ++i) {
                left[i] = pending[i * 2];
                right[i] = pending[i * 2 + 1];
            }
            return;
        }
        auto* out = reinterpret_cast<s16*>(pcm->data[0]);
        for (usize i = 0; i < count * 2; ++i) {
            out[i] = static_cast<s16>(std::lround(std::clamp(pending[i], -1.0f, 1.0f) * 32767.0f));
        }
    }

    /// Encodes the whole audio frames of the pending audio.
    Result<void> encode_pending(bool pad) {
        const usize frame_size = static_cast<usize>(audio->frame_size);
        while (pending.size() >= frame_size * 2 || (pad && !pending.empty())) {
            if (pending.size() < frame_size * 2) {
                pending.resize(frame_size * 2, 0.0f);
            }
            if (const int rc = av_frame_make_writable(pcm.get()); rc < 0) {
                return av_fail(rc, "FFmpeg frame");
            }
            put_samples(frame_size);
            pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(frame_size * 2));
            pcm->pts = audio_samples;
            audio_samples += static_cast<s64>(frame_size);
            if (const int rc = avcodec_send_frame(audio.get(), pcm.get()); rc < 0) {
                return av_fail(rc, "The audio encoder failed");
            }
            if (auto r = drain(audio.get(), audio_stream); !r.ok()) {
                return r;
            }
        }
        return {};
    }
};

/// Sets up the video, the audio and the program stream muxer with the limits of the disc.
Result<std::unique_ptr<DvdStreamWriter>> DvdStreamWriter::create(const std::filesystem::path& file,
                                                                 const DvdVideoFormat& format) {
    const DiscProfile& profile = profile_of(format.disc);
    if (format.video_kbps < profile.min_video || format.video_kbps > profile.max_video ||
        format.audio_kbps < profile.min_audio || format.audio_kbps > profile.max_audio ||
        format.video_kbps + format.audio_kbps > profile.max_total) {
        /// Gives a range of rates as text.
        const auto range = [](u32 low, u32 high) {
            return std::to_string(low) + (low == high ? "" : " to " + std::to_string(high)) + " kbit/s";
        };
        return fail(ErrorCode::invalid_argument,
                    "The rates of the disc must be " + range(profile.min_video, profile.max_video) + " for video and " +
                        range(profile.min_audio, profile.max_audio) + " for audio, at most " +
                        std::to_string(profile.max_total) + " kbit/s together");
    }
    auto impl = std::make_unique<Impl>();
    impl->format = format;
    impl->url = path_to_utf8(file);
    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_alloc_output_context2(&raw, nullptr, profile.muxer, impl->url.c_str());
        rc < 0 || !raw) {
        return av_fail(rc < 0 ? rc : AVERROR_MUXER_NOT_FOUND, "FFmpeg has no muxer for this disc");
    }
    impl->output.reset(raw);

    const AVCodec* video_codec = avcodec_find_encoder(profile.video);
    const AVCodec* audio_codec = avcodec_find_encoder(profile.audio);
    if (video_codec == nullptr || audio_codec == nullptr) {
        return fail(ErrorCode::unsupported, "FFmpeg has no video or audio encoder for this disc");
    }
    impl->video.reset(avcodec_alloc_context3(video_codec));
    impl->audio.reset(avcodec_alloc_context3(audio_codec));
    impl->yuv.reset(av_frame_alloc());
    impl->pcm.reset(av_frame_alloc());
    impl->packet.reset(av_packet_alloc());
    if (!impl->video || !impl->audio || !impl->yuv || !impl->pcm || !impl->packet) {
        return fail(ErrorCode::internal, "Out of memory for the DVD encoder");
    }

    AVCodecContext* v = impl->video.get();
    const AVRational rate = frame_rate(format.system);
    const FrameSize size = disc_frame_size(format);
    v->width = static_cast<int>(size.width);
    v->height = static_cast<int>(size.height);
    v->time_base = av_inv_q(rate);
    v->framerate = rate;
    v->pix_fmt = AV_PIX_FMT_YUV420P;
    v->sample_aspect_ratio = pixel_aspect(size, format);
    v->bit_rate = static_cast<s64>(format.video_kbps) * 1000;
    v->rc_max_rate = std::min<s64>(profile.max_video, profile.max_total - format.audio_kbps) * 1000;
    v->rc_min_rate = profile.constant_rate ? v->bit_rate : 0;
    v->rc_buffer_size = profile.video_buffer;
    v->gop_size = format.system == TvSystem::ntsc ? 18 : 15;
    v->max_b_frames = 2;
    // A Super Video CD has room for the scan information in its video. The disc writer fills it.
    AVDictionary* video_options = nullptr;
    if (format.disc == VideoDisc::super_video_cd) {
        av_dict_set_int(&video_options, "scan_offset", 1, 0);
    }
    const int opened = avcodec_open2(v, video_codec, &video_options);
    av_dict_free(&video_options);
    if (opened < 0) {
        return av_fail(opened, "Cannot open the video encoder");
    }

    AVCodecContext* a = impl->audio.get();
    a->sample_rate = profile.audio_rate;
    a->sample_fmt = profile.samples;
    a->bit_rate = static_cast<s64>(format.audio_kbps) * 1000;
    a->time_base = AVRational{1, profile.audio_rate};
    av_channel_layout_default(&a->ch_layout, 2);
    if (const int rc = avcodec_open2(a, audio_codec, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open the audio encoder");
    }

    impl->video_stream = avformat_new_stream(raw, nullptr);
    impl->audio_stream = avformat_new_stream(raw, nullptr);
    if (impl->video_stream == nullptr || impl->audio_stream == nullptr) {
        return fail(ErrorCode::internal, "Out of memory for the DVD streams");
    }
    impl->video_stream->time_base = v->time_base;
    impl->video_stream->sample_aspect_ratio = v->sample_aspect_ratio;
    impl->audio_stream->time_base = a->time_base;
    avcodec_parameters_from_context(impl->video_stream->codecpar, v);
    avcodec_parameters_from_context(impl->audio_stream->codecpar, a);

    impl->yuv->format = AV_PIX_FMT_YUV420P;
    impl->yuv->width = v->width;
    impl->yuv->height = v->height;
    impl->pcm->format = profile.samples;
    impl->pcm->sample_rate = profile.audio_rate;
    impl->pcm->nb_samples = a->frame_size;
    av_channel_layout_default(&impl->pcm->ch_layout, 2);
    if (av_frame_get_buffer(impl->yuv.get(), 0) < 0 || av_frame_get_buffer(impl->pcm.get(), 0) < 0) {
        return fail(ErrorCode::internal, "Out of memory for the DVD frames");
    }

    if (const int rc = avio_open(&raw->pb, impl->url.c_str(), AVIO_FLAG_WRITE); rc < 0) {
        return av_fail(rc, "Cannot create " + impl->url);
    }
    impl->opened_io = true;
    AVDictionary* options = nullptr;
    av_dict_set_int(&options, "packetsize", profile.pack_size, 0);
    av_dict_set_int(&options, "muxrate", profile.mux_rate, 0);
    if (profile.constant_rate) {
        // The first picture shows after the time that its 36000 + 3 x 1200 ticks of sectors need to arrive.
        av_dict_set_int(&options, "preload", 440000, 0);
        raw->max_delay = 700000;
    }
    const int rc = avformat_write_header(raw, &options);
    av_dict_free(&options);
    if (rc < 0) {
        return av_fail(rc, "Cannot write the start of " + impl->url);
    }
    return std::unique_ptr<DvdStreamWriter>(new DvdStreamWriter(std::move(impl)));
}

/// Keeps the state.
DvdStreamWriter::DvdStreamWriter(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Closes the file when the writer did not finish.
DvdStreamWriter::~DvdStreamWriter() {
    if (impl_ && impl_->opened_io && impl_->output) {
        avio_closep(&impl_->output->pb);
    }
}

/// Fits the picture into the frame when its size is not the frame size, converts it to YUV and encodes it.
Result<void> DvdStreamWriter::write_frame(const RgbFrame& frame) {
    auto& s = *impl_;
    if (s.finished || !frame.valid()) {
        return fail(ErrorCode::invalid_argument, s.finished ? "The DVD stream is finished" : "The picture is empty");
    }
    const RgbFrame* source = &frame;
    RgbFrame fitted;
    if (FrameSize{frame.width, frame.height} != disc_frame_size(s.format)) {
        auto fit = fit_rgb(s.fit, frame, s.format);
        if (!fit.ok()) {
            return fit.error();
        }
        fitted = std::move(fit).value();
        source = &fitted;
    }
    if (auto r = to_yuv_frame(s.to_yuv, *source, s.yuv.get()); !r.ok()) {
        return r;
    }
    s.yuv->pts = s.frames++;
    if (const int rc = avcodec_send_frame(s.video.get(), s.yuv.get()); rc < 0) {
        return av_fail(rc, "The video encoder failed");
    }
    return s.drain(s.video.get(), s.video_stream);
}

/// Adds the samples to the pending audio and encodes the whole audio frames.
Result<void> DvdStreamWriter::write_audio(std::span<const f32> stereo) {
    auto& s = *impl_;
    if (s.finished) {
        return fail(ErrorCode::invalid_argument, "The DVD stream is finished");
    }
    s.pending.insert(s.pending.end(), stereo.begin(), stereo.end() - static_cast<std::ptrdiff_t>(stereo.size() % 2));
    return s.encode_pending(false);
}

/// Pads the audio to the video length, flushes both encoders and writes the end of the stream.
Result<void> DvdStreamWriter::finish() {
    auto& s = *impl_;
    if (s.finished) {
        return {};
    }
    s.finished = true;
    const s64 wanted = samples_for_frames(s.frames, s.format);
    const s64 have = s.audio_samples + static_cast<s64>(s.pending.size() / 2);
    if (have < wanted) {
        s.pending.resize(s.pending.size() + static_cast<usize>(wanted - have) * 2, 0.0f);
    }
    if (auto r = s.encode_pending(true); !r.ok()) {
        return r;
    }
    for (auto [codec, stream] : {std::pair{s.video.get(), s.video_stream}, std::pair{s.audio.get(), s.audio_stream}}) {
        if (const int rc = avcodec_send_frame(codec, nullptr); rc < 0 && rc != AVERROR_EOF) {
            return av_fail(rc, "The DVD encoder failed");
        }
        if (auto r = s.drain(codec, stream); !r.ok()) {
            return r;
        }
    }
    if (const int rc = av_write_trailer(s.output.get()); rc < 0) {
        return av_fail(rc, "Cannot write the end of " + s.url);
    }
    s.opened_io = false;
    if (const int rc = avio_closep(&s.output->pb); rc < 0) {
        return av_fail(rc, "Cannot close " + s.url);
    }
    return {};
}

/// Gives the frame count.
s64 DvdStreamWriter::frames() const noexcept {
    return impl_->frames;
}

/// Multiplies the frame count by the frame time.
s64 DvdStreamWriter::duration() const noexcept {
    return impl_->frames * dvd_frame_ticks(impl_->format.system);
}

/// Gives the format.
const DvdVideoFormat& DvdStreamWriter::format() const noexcept {
    return impl_->format;
}

/// Opens the file, finds the streams and reads their parameters.
Result<VideoInfo> probe_video(const std::filesystem::path& file) {
    const std::string url = path_to_utf8(file);
    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_open_input(&raw, url.c_str(), nullptr, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open " + url);
    }
    InputPtr input(raw);
    if (const int rc = avformat_find_stream_info(raw, nullptr); rc < 0) {
        return av_fail(rc, "Cannot read " + url);
    }
    VideoInfo info;
    info.container = raw->iformat != nullptr && raw->iformat->name != nullptr ? raw->iformat->name : "";
    if (raw->duration > 0) {
        info.duration = av_rescale(raw->duration, kDvdTicksPerSecond, AV_TIME_BASE);
    }
    const int video = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0) {
        return fail(ErrorCode::parse, url + " has no video");
    }
    const AVStream* vs = raw->streams[video];
    info.codec = avcodec_get_name(vs->codecpar->codec_id);
    info.width = static_cast<u32>(vs->codecpar->width);
    info.height = static_cast<u32>(vs->codecpar->height);
    const AVRational rate = vs->avg_frame_rate.num > 0 ? vs->avg_frame_rate : vs->r_frame_rate;
    info.frame_rate = rate.den > 0 ? av_q2d(rate) : 0.0;
    const AVRational sar = vs->codecpar->sample_aspect_ratio;
    const f64 pixel = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0;
    info.display_aspect = info.height > 0 ? static_cast<f64>(info.width) * pixel / info.height : 0.0;
    const int audio = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, video, nullptr, 0);
    if (audio >= 0) {
        const AVCodecParameters* ap = raw->streams[audio]->codecpar;
        info.audio_codec = avcodec_get_name(ap->codec_id);
        info.audio_rate = static_cast<u32>(ap->sample_rate);
        info.audio_channels = static_cast<u16>(ap->ch_layout.nb_channels);
    }
    return info;
}

/// Opens the file with FFmpeg, decodes its first video frame and converts it to RGB.
Result<RgbFrame> read_picture(const std::filesystem::path& file) {
    const std::string url = path_to_utf8(file);
    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_open_input(&raw, url.c_str(), nullptr, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open " + url);
    }
    InputPtr input(raw);
    if (const int rc = avformat_find_stream_info(raw, nullptr); rc < 0) {
        return av_fail(rc, "Cannot read " + url);
    }
    const int index = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (index < 0) {
        return fail(ErrorCode::parse, url + " is not a picture");
    }
    const AVCodec* codec = avcodec_find_decoder(raw->streams[index]->codecpar->codec_id);
    if (codec == nullptr) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot decode " + url);
    }
    CodecPtr ctx(avcodec_alloc_context3(codec));
    FramePtr frame(av_frame_alloc());
    PacketPtr packet(av_packet_alloc());
    if (!ctx || !frame || !packet) {
        return fail(ErrorCode::internal, "Out of memory for FFmpeg");
    }
    avcodec_parameters_to_context(ctx.get(), raw->streams[index]->codecpar);
    if (const int rc = avcodec_open2(ctx.get(), codec, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open the decoder of " + url);
    }
    bool sent_end = false;
    for (;;) {
        const int rc = avcodec_receive_frame(ctx.get(), frame.get());
        if (rc == 0) {
            break;
        }
        if (rc != AVERROR(EAGAIN) || sent_end) {
            return rc == AVERROR_EOF ? fail(ErrorCode::parse, url + " has no picture")
                                     : av_fail(rc, "Cannot decode " + url);
        }
        const int read = av_read_frame(raw, packet.get());
        if (read < 0) {
            avcodec_send_packet(ctx.get(), nullptr);
            sent_end = true;
            continue;
        }
        if (packet->stream_index == index) {
            avcodec_send_packet(ctx.get(), packet.get());
        }
        av_packet_unref(packet.get());
    }
    RgbFrame out;
    out.width = static_cast<u32>(frame->width);
    out.height = static_cast<u32>(frame->height);
    out.pixels.resize(static_cast<usize>(out.width) * out.height * 3);
    SwsPtr sws(sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format), frame->width,
                              frame->height, AV_PIX_FMT_RGB24, SWS_BICUBIC, nullptr, nullptr, nullptr));
    if (!sws) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot convert " + url);
    }
    u8* dst[4] = {out.pixels.data(), nullptr, nullptr, nullptr};
    const int dst_linesize[4] = {static_cast<int>(out.width * 3), 0, 0, 0};
    sws_scale(sws.get(), frame->data, frame->linesize, 0, frame->height, dst, dst_linesize);
    return out;
}

namespace {

/// Copies a full DVD frame of a video into a part of another frame, scaled with the nearest pixel.
void put_into(RgbFrame& frame, const RgbFrame& video, const DvdMenuVideo& part) {
    const auto x0 = static_cast<u32>(std::clamp(part.left, 0.0, 1.0) * frame.width);
    const auto y0 = static_cast<u32>(std::clamp(part.top, 0.0, 1.0) * frame.height);
    const auto x1 = static_cast<u32>(std::clamp(part.right, 0.0, 1.0) * frame.width);
    const auto y1 = static_cast<u32>(std::clamp(part.bottom, 0.0, 1.0) * frame.height);
    if (x1 <= x0 || y1 <= y0 || !video.valid()) {
        return;
    }
    for (u32 y = y0; y < y1; ++y) {
        const usize sy = static_cast<usize>(y - y0) * video.height / (y1 - y0);
        for (u32 x = x0; x < x1; ++x) {
            const usize sx = static_cast<usize>(x - x0) * video.width / (x1 - x0);
            std::memcpy(&frame.pixels[(static_cast<usize>(y) * frame.width + x) * 3],
                        &video.pixels[(sy * video.width + sx) * 3], 3);
        }
    }
}

/// Gives the frames of one clip at the frame rate of the DVD, fitted into the frame. Pictures and video files are
/// the two kinds.
class ClipFrames {
public:
    /// Lets derived clips be deleted through the base.
    virtual ~ClipFrames() = default;
    /// Gives the next frame, or nothing at the end of the clip.
    [[nodiscard]] virtual Result<std::optional<RgbFrame>> next() = 0;
    /// Gives the length of the clip in ticks, or 0 when it is not known.
    [[nodiscard]] virtual s64 length() const noexcept = 0;
};

/// Shows a picture for a time, with a crossfade into the next picture at its end.
class PictureFrames final : public ClipFrames {
public:
    /// Keeps the fitted picture, the next fitted picture (for the crossfade) and the times.
    PictureFrames(RgbFrame picture, std::optional<RgbFrame> next, s64 duration, s64 crossfade, TvSystem system)
        : picture_(std::move(picture)), next_(std::move(next)), system_(system) {
        const s64 ft = dvd_frame_ticks(system);
        total_ = std::max<s64>(1, (duration + ft / 2) / ft);
        fade_ = next_ ? std::min(total_, std::max<s64>(0, (crossfade + ft / 2) / ft)) : 0;
    }
    /// Gives the picture, or a mix with the next picture in the last frames.
    Result<std::optional<RgbFrame>> next() override {
        if (index_ >= total_) {
            return std::optional<RgbFrame>{};
        }
        const s64 i = index_++;
        const s64 fade_start = total_ - fade_;
        if (fade_ > 0 && i >= fade_start) {
            return std::optional<RgbFrame>(
                blend(picture_, *next_, static_cast<f64>(i - fade_start + 1) / static_cast<f64>(fade_ + 1)));
        }
        return std::optional<RgbFrame>(picture_);
    }
    /// Gives the frame count times the frame time.
    s64 length() const noexcept override { return total_ * dvd_frame_ticks(system_); }

private:
    RgbFrame picture_;
    std::optional<RgbFrame> next_;
    TvSystem system_;
    s64 total_{0};
    s64 fade_{0};
    s64 index_{0};
};

/// Decodes a video file from its in time to its out time and repeats or skips frames for the DVD frame rate.
class VideoFrames final : public ClipFrames {
public:
    /// Opens the file and its video decoder, and moves to the in time.
    static Result<std::unique_ptr<VideoFrames>> open(const DvdClip& clip, const DvdVideoFormat& format) {
        auto v = std::unique_ptr<VideoFrames>(new VideoFrames(format));
        v->url_ = path_to_utf8(clip.path);
        AVFormatContext* raw = nullptr;
        if (const int rc = avformat_open_input(&raw, v->url_.c_str(), nullptr, nullptr); rc < 0) {
            return av_fail(rc, "Cannot open " + v->url_);
        }
        v->input_.reset(raw);
        if (const int rc = avformat_find_stream_info(raw, nullptr); rc < 0) {
            return av_fail(rc, "Cannot read " + v->url_);
        }
        v->index_ = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (v->index_ < 0) {
            return fail(ErrorCode::parse, v->url_ + " has no video");
        }
        AVStream* st = raw->streams[v->index_];
        const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
        if (codec == nullptr) {
            return fail(ErrorCode::unsupported, "FFmpeg cannot decode the video of " + v->url_);
        }
        v->codec_.reset(avcodec_alloc_context3(codec));
        v->frame_.reset(av_frame_alloc());
        v->packet_.reset(av_packet_alloc());
        if (!v->codec_ || !v->frame_ || !v->packet_) {
            return fail(ErrorCode::internal, "Out of memory for FFmpeg");
        }
        avcodec_parameters_to_context(v->codec_.get(), st->codecpar);
        if (const int rc = avcodec_open2(v->codec_.get(), codec, nullptr); rc < 0) {
            return av_fail(rc, "Cannot open the video decoder of " + v->url_);
        }
        v->time_base_ = av_q2d(st->time_base);
        v->start_ = st->start_time != AV_NOPTS_VALUE ? static_cast<f64>(st->start_time) * v->time_base_ : 0.0;
        v->in_ = static_cast<f64>(clip.in) / kDvdTicksPerSecond;
        f64 end = raw->duration > 0 ? static_cast<f64>(raw->duration) / AV_TIME_BASE : 0.0;
        if (clip.out > 0) {
            end = end > 0.0 ? std::min(end, static_cast<f64>(clip.out) / kDvdTicksPerSecond)
                            : static_cast<f64>(clip.out) / kDvdTicksPerSecond;
        }
        v->out_ = end;
        if (clip.in > 0) {
            const s64 target = static_cast<s64>((v->start_ + v->in_) / v->time_base_);
            av_seek_frame(raw, v->index_, target, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(v->codec_.get());
        }
        return v;
    }

    /// Gives the next DVD frame: the newest decoded frame at its time, or nothing at the end.
    Result<std::optional<RgbFrame>> next() override {
        const f64 t =
            in_ + static_cast<f64>(emitted_) * static_cast<f64>(dvd_frame_ticks(format_.system)) / kDvdTicksPerSecond;
        if (out_ > 0.0 && t >= out_ - 1e-6) {
            return std::optional<RgbFrame>{};
        }
        // Decode until the next decoded frame is after t, keeping the newest frame at or before t.
        while (!ended_ && (!ahead_ || ahead_time_ <= t + 1e-6)) {
            if (ahead_) {
                current_ = std::move(ahead_);
                ahead_.reset();
            }
            auto got = decode_one();
            if (!got.ok()) {
                return got.error();
            }
        }
        if (!current_) {
            if (ended_ && !ahead_) {
                return std::optional<RgbFrame>{};
            }
            current_ = ahead_;  // The first frame is a little after the in time.
        }
        if (ended_ && !ahead_ && out_ <= 0.0 && t >= last_time_ + frame_length_) {
            return std::optional<RgbFrame>{};
        }
        ++emitted_;
        return std::optional<RgbFrame>(*current_);
    }

    /// Gives out minus in when the end is known.
    s64 length() const noexcept override {
        return out_ > 0.0 ? static_cast<s64>(std::llround((out_ - in_) * kDvdTicksPerSecond)) : 0;
    }

private:
    /// Keeps the frame settings.
    explicit VideoFrames(const DvdVideoFormat& format) : format_(format) {}

    /// Decodes one frame into ahead_, or sets ended_.
    Result<void> decode_one() {
        for (;;) {
            const int rc = avcodec_receive_frame(codec_.get(), frame_.get());
            if (rc == 0) {
                const s64 pts = frame_->best_effort_timestamp;
                const f64 time =
                    (pts == AV_NOPTS_VALUE ? last_time_ + frame_length_ : static_cast<f64>(pts) * time_base_) - start_;
                if (time + 1e-6 < in_ - frame_length_) {
                    continue;  // Before the in time: the seek went to the key frame before it.
                }
                if (frame_->duration > 0) {
                    frame_length_ = static_cast<f64>(frame_->duration) * time_base_;
                }
                last_time_ = time;
                u32 dw = static_cast<u32>(frame_->width);
                u32 dh = static_cast<u32>(frame_->height);
                if (frame_->sample_aspect_ratio.num > 0 && frame_->sample_aspect_ratio.den > 0) {
                    dw = static_cast<u32>(std::lround(dw * av_q2d(frame_->sample_aspect_ratio)));
                }
                auto fitted = fit_into_frame(sws_, frame_->data, frame_->linesize, frame_->width, frame_->height,
                                             static_cast<AVPixelFormat>(frame_->format), dw, dh, format_);
                if (!fitted.ok()) {
                    return fitted.error();
                }
                ahead_ = std::move(fitted).value();
                ahead_time_ = time;
                return {};
            }
            if (rc == AVERROR_EOF) {
                ended_ = true;
                return {};
            }
            if (rc != AVERROR(EAGAIN)) {
                return av_fail(rc, "Cannot decode the video of " + url_);
            }
            const int read = av_read_frame(input_.get(), packet_.get());
            if (read < 0) {
                avcodec_send_packet(codec_.get(), nullptr);
                continue;
            }
            if (packet_->stream_index == index_) {
                avcodec_send_packet(codec_.get(), packet_.get());
            }
            av_packet_unref(packet_.get());
        }
    }

    DvdVideoFormat format_;
    std::string url_;
    InputPtr input_;
    CodecPtr codec_;
    FramePtr frame_;
    PacketPtr packet_;
    SwsPtr sws_;
    int index_{-1};
    f64 time_base_{0.0};
    f64 start_{0.0};
    f64 in_{0.0};
    f64 out_{0.0};
    f64 last_time_{0.0};
    f64 frame_length_{1.0 / 25.0};
    s64 emitted_{0};
    bool ended_{false};
    std::optional<RgbFrame> current_;
    std::optional<RgbFrame> ahead_;
    f64 ahead_time_{0.0};
};

/// Reads a picture and fits it into the frame of the disc.
Result<RgbFrame> fitted_picture(const std::filesystem::path& file, const DvdVideoFormat& format) {
    auto picture = read_picture(file);
    if (!picture.ok()) {
        return picture.error();
    }
    SwsPtr sws;
    return fit_rgb(sws, picture.value(), format);
}

}  // namespace

/// Opens each clip in turn, writes its frames and the sound up to the end of each frame, and reports the progress.
Result<DvdEncodeReport> encode_dvd_title(const DvdTitleSource& source, const std::filesystem::path& file,
                                         const DvdVideoFormat& format, const DvdEncodeProgress& progress,
                                         const std::atomic<bool>* cancel) {
    if (source.clips.empty()) {
        return fail(ErrorCode::invalid_argument, "The title has no clips");
    }
    auto writer = DvdStreamWriter::create(file, format);
    if (!writer.ok()) {
        return writer.error();
    }
    auto& out = *writer.value();
    const TvSystem system = format.system;
    std::unique_ptr<AudioFeed> music = source.music.empty() ? nullptr : open_feed(source.music, 0, format.disc);

    // The fitted pictures, read once each, for the crossfades.
    std::vector<std::optional<RgbFrame>> pictures(source.clips.size());
    s64 total = 0;
    for (usize i = 0; i < source.clips.size(); ++i) {
        const auto& c = source.clips[i];
        if (c.kind == DvdClip::Kind::picture) {
            auto p = fitted_picture(c.path, format);
            if (!p.ok()) {
                return p.error();
            }
            pictures[i] = std::move(p).value();
            total += c.duration > 0 ? c.duration : source.slide_time;
        } else if (c.out > c.in) {
            total += c.out - c.in;
        }
    }

    DvdEncodeReport report;
    std::vector<f32> audio;
    for (usize i = 0; i < source.clips.size(); ++i) {
        const auto& c = source.clips[i];
        report.clip_starts.push_back(out.duration());
        std::unique_ptr<ClipFrames> frames;
        std::unique_ptr<AudioFeed> clip_sound;
        if (c.kind == DvdClip::Kind::picture) {
            std::optional<RgbFrame> next;
            if (i + 1 < source.clips.size() && pictures[i + 1]) {
                next = pictures[i + 1];
            }
            frames = std::make_unique<PictureFrames>(*pictures[i], std::move(next),
                                                     c.duration > 0 ? c.duration : source.slide_time, source.crossfade,
                                                     system);
            clip_sound = std::make_unique<SilenceFeed>();
        } else {
            auto v = VideoFrames::open(c, format);
            if (!v.ok()) {
                return v.error();
            }
            frames = std::move(v).value();
            if (!music) {
                clip_sound = open_feed(c.path, c.in, format.disc);
            }
        }
        AudioFeed& sound = music ? *music : *clip_sound;
        for (;;) {
            if (cancel != nullptr && cancel->load()) {
                return stopped();
            }
            auto frame = frames->next();
            if (!frame.ok()) {
                return frame.error();
            }
            if (!frame.value()) {
                break;
            }
            if (auto r = out.write_frame(*frame.value()); !r.ok()) {
                return r.error();
            }
            const s64 want = samples_for_frames(out.frames(), format) - samples_for_frames(out.frames() - 1, format);
            audio.resize(static_cast<usize>(want) * 2);
            if (auto r = sound.read(audio); !r.ok()) {
                return r.error();
            }
            if (auto r = out.write_audio(audio); !r.ok()) {
                return r.error();
            }
            if (progress && out.frames() % 15 == 0) {
                progress(out.duration(), total);
            }
        }
    }
    if (out.frames() == 0) {
        return fail(ErrorCode::parse, "The clips of the title gave no frames");
    }
    if (auto r = out.finish(); !r.ok()) {
        return r.error();
    }
    report.frames = out.frames();
    report.duration = out.duration();
    if (progress) {
        progress(report.duration, std::max(total, report.duration));
    }
    return report;
}

/// Takes the alpha from the difference of the two paints and the colour from the black paint.
Result<RgbaFrame> overlay_from_mattes(const RgbFrame& on_black, const RgbFrame& on_white) {
    if (!on_black.valid() || !on_white.valid() || on_black.width != on_white.width ||
        on_black.height != on_white.height) {
        return fail(ErrorCode::invalid_argument, "The two paints of the overlay must have the same size");
    }
    RgbaFrame out{on_black.width, on_black.height, {}};
    const usize count = static_cast<usize>(out.width) * out.height;
    out.pixels.resize(count * 4);
    for (usize i = 0; i < count; ++i) {
        const u8* b = &on_black.pixels[i * 3];
        const u8* w = &on_white.pixels[i * 3];
        int diff = 0;
        for (int c = 0; c < 3; ++c) {
            diff = std::max(diff, static_cast<int>(w[c]) - static_cast<int>(b[c]));
        }
        const int alpha = 255 - std::clamp(diff, 0, 255);
        u8* o = &out.pixels[i * 4];
        for (int c = 0; c < 3; ++c) {
            o[c] = alpha == 0 ? 0 : static_cast<u8>(std::min(255, (static_cast<int>(b[c]) * 255 + alpha / 2) / alpha));
        }
        o[3] = static_cast<u8>(alpha);
    }
    return out;
}

/// Maps each frame pixel to its overlay pixel once for each row and column, then mixes by alpha.
void lay_over(RgbFrame& frame, const RgbaFrame& overlay) {
    if (!frame.valid() || !overlay.valid()) {
        return;
    }
    std::vector<usize> columns(frame.width);
    for (u32 x = 0; x < frame.width; ++x) {
        columns[x] = static_cast<usize>(static_cast<u64>(x) * overlay.width / frame.width);
    }
    for (u32 y = 0; y < frame.height; ++y) {
        const usize oy = static_cast<usize>(static_cast<u64>(y) * overlay.height / frame.height);
        const u8* orow = &overlay.pixels[oy * overlay.width * 4];
        u8* frow = &frame.pixels[static_cast<usize>(y) * frame.width * 3];
        for (u32 x = 0; x < frame.width; ++x) {
            const u8* o = orow + columns[x] * 4;
            const u32 a = o[3];
            if (a == 0) {
                continue;
            }
            u8* f = frow + static_cast<usize>(x) * 3;
            if (a == 255) {
                f[0] = o[0];
                f[1] = o[1];
                f[2] = o[2];
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                f[c] = static_cast<u8>((o[c] * a + f[c] * (255 - a) + 127) / 255);
            }
        }
    }
}

/// Writes the frames of the length: the still picture, or the video frames with the overlay, opening the video again
/// at its end. The music fills the sound of each frame, then silence.
Result<DvdEncodeReport> encode_dvd_menu(const DvdMenuSource& source, const std::filesystem::path& file,
                                        const DvdVideoFormat& format, const DvdEncodeProgress& progress,
                                        const std::atomic<bool>* cancel) {
    if (source.video.empty() && !source.still.valid()) {
        return fail(ErrorCode::invalid_argument, "The menu has no picture and no video");
    }
    // The still picture fitted into the frame once, for menus whose videos go over it.
    RgbFrame still_frame;
    if (source.video.empty() && !source.videos.empty()) {
        SwsPtr sws;
        auto fitted = fit_rgb(sws, source.still, format);
        if (!fitted.ok()) {
            return fitted.error();
        }
        still_frame = std::move(fitted).value();
    }
    auto writer = DvdStreamWriter::create(file, format);
    if (!writer.ok()) {
        return writer.error();
    }
    auto& out = *writer.value();
    const TvSystem system = format.system;
    const s64 frame_ticks = dvd_frame_ticks(system);
    const s64 count = std::max<s64>(1, (source.length + frame_ticks - 1) / frame_ticks);
    std::unique_ptr<AudioFeed> sound =
        source.music.empty() ? std::make_unique<SilenceFeed>() : open_feed(source.music, 0, format.disc);
    const DvdClip clip{DvdClip::Kind::video, source.video, 0, 0, 0};
    std::unique_ptr<VideoFrames> video;
    // The videos in parts of the frame: each one opens at its start time, and again at its end.
    std::vector<std::unique_ptr<VideoFrames>> parts(source.videos.size());
    /// Gives the next frame of a part video, from its start again at its end.
    auto part_frame = [&](usize i) -> Result<RgbFrame> {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!parts[i]) {
                const DvdClip c{DvdClip::Kind::video, source.videos[i].file, source.videos[i].start, 0, 0};
                auto v = VideoFrames::open(c, format);
                if (!v.ok()) {
                    return v.error();
                }
                parts[i] = std::move(v).value();
            }
            auto next = parts[i]->next();
            if (!next.ok()) {
                return next.error();
            }
            if (next.value()) {
                return std::move(*next.value());
            }
            parts[i].reset();
        }
        return fail(ErrorCode::parse, "The video " + path_to_utf8(source.videos[i].file) + " gave no frames");
    };
    std::vector<f32> audio;
    for (s64 i = 0; i < count; ++i) {
        if (cancel != nullptr && cancel->load()) {
            return stopped();
        }
        if (source.video.empty() && source.videos.empty()) {
            if (auto r = out.write_frame(source.still); !r.ok()) {
                return r.error();
            }
        } else if (source.video.empty()) {
            RgbFrame frame = still_frame;
            for (usize v = 0; v < parts.size(); ++v) {
                auto part = part_frame(v);
                if (!part.ok()) {
                    return part.error();
                }
                put_into(frame, part.value(), source.videos[v]);
            }
            lay_over(frame, source.overlay);
            if (auto r = out.write_frame(frame); !r.ok()) {
                return r.error();
            }
        } else {
            std::optional<RgbFrame> frame;
            for (int attempt = 0; attempt < 2 && !frame; ++attempt) {
                if (!video) {
                    auto v = VideoFrames::open(clip, format);
                    if (!v.ok()) {
                        return v.error();
                    }
                    video = std::move(v).value();
                }
                auto next = video->next();
                if (!next.ok()) {
                    return next.error();
                }
                frame = std::move(next).value();
                if (!frame) {
                    video.reset();  // The end of the video: it starts again.
                }
            }
            if (!frame) {
                return fail(ErrorCode::parse, "The video " + path_to_utf8(source.video) + " gave no frames");
            }
            for (usize v = 0; v < parts.size(); ++v) {
                auto part = part_frame(v);
                if (!part.ok()) {
                    return part.error();
                }
                put_into(*frame, part.value(), source.videos[v]);
            }
            lay_over(*frame, source.overlay);
            if (auto r = out.write_frame(*frame); !r.ok()) {
                return r.error();
            }
        }
        const s64 want = samples_for_frames(out.frames(), format) - samples_for_frames(out.frames() - 1, format);
        audio.resize(static_cast<usize>(want) * 2);
        if (auto r = sound->read(audio); !r.ok()) {
            return r.error();
        }
        if (auto r = out.write_audio(audio); !r.ok()) {
            return r.error();
        }
        if (progress && out.frames() % 15 == 0) {
            progress(out.duration(), count * frame_ticks);
        }
    }
    if (auto r = out.finish(); !r.ok()) {
        return r.error();
    }
    DvdEncodeReport report;
    report.frames = out.frames();
    report.duration = out.duration();
    report.clip_starts = {0};
    if (progress) {
        progress(report.duration, report.duration);
    }
    return report;
}

/// Encodes the picture with a fixed quantizer, from the best quality to the lowest one, until its size is small enough.
Result<std::vector<u8>> encode_disc_still(const RgbFrame& picture, FrameSize size, const DvdVideoFormat& format,
                                          usize max_bytes) {
    if (!picture.valid() || size.width == 0 || size.height == 0 || size.width % 2 != 0 || size.height % 2 != 0) {
        return fail(ErrorCode::invalid_argument, "The still has no picture or a bad size");
    }
    SwsPtr sws;
    auto fitted = fit_rgb(sws, picture, size, av_q2d(display_aspect(format)));
    if (!fitted.ok()) {
        return fitted.error();
    }
    FramePtr yuv(av_frame_alloc());
    PacketPtr packet(av_packet_alloc());
    if (!yuv || !packet) {
        return fail(ErrorCode::internal, "Out of memory for the still");
    }
    yuv->format = AV_PIX_FMT_YUV420P;
    yuv->width = static_cast<int>(size.width);
    yuv->height = static_cast<int>(size.height);
    if (av_frame_get_buffer(yuv.get(), 0) < 0) {
        return fail(ErrorCode::internal, "Out of memory for the still");
    }
    SwsPtr to_yuv;
    if (auto r = to_yuv_frame(to_yuv, fitted.value(), yuv.get()); !r.ok()) {
        return r.error();
    }
    const AVCodec* codec = avcodec_find_encoder(profile_of(format.disc).video);
    if (codec == nullptr) {
        return fail(ErrorCode::unsupported, "FFmpeg has no video encoder for this disc");
    }
    const AVRational rate = frame_rate(format.system);
    constexpr int kWorstQuantizer = 31;
    for (int quantizer = 2; quantizer <= kWorstQuantizer; ++quantizer) {
        CodecPtr v(avcodec_alloc_context3(codec));
        if (!v) {
            return fail(ErrorCode::internal, "Out of memory for the still");
        }
        v->width = yuv->width;
        v->height = yuv->height;
        v->time_base = av_inv_q(rate);
        v->framerate = rate;
        v->pix_fmt = AV_PIX_FMT_YUV420P;
        v->sample_aspect_ratio = pixel_aspect(size, format);
        v->gop_size = 1;
        v->flags |= AV_CODEC_FLAG_QSCALE;
        v->global_quality = quantizer * FF_QP2LAMBDA;
        yuv->quality = v->global_quality;
        yuv->pts = 0;
        if (const int rc = avcodec_open2(v.get(), codec, nullptr); rc < 0) {
            return av_fail(rc, "Cannot open the video encoder");
        }
        if (avcodec_send_frame(v.get(), yuv.get()) < 0 || avcodec_send_frame(v.get(), nullptr) < 0 ||
            avcodec_receive_packet(v.get(), packet.get()) < 0) {
            return fail(ErrorCode::internal, "The video encoder failed");
        }
        std::vector<u8> out(packet->data, packet->data + packet->size);
        av_packet_unref(packet.get());
        static constexpr std::array<u8, 4> kSequenceEnd{0, 0, 1, 0xB7};
        if (out.size() < kSequenceEnd.size() ||
            !std::equal(kSequenceEnd.begin(), kSequenceEnd.end(), out.end() - kSequenceEnd.size())) {
            out.insert(out.end(), kSequenceEnd.begin(), kSequenceEnd.end());
        }
        if (out.size() <= max_bytes) {
            return out;
        }
    }
    return fail(ErrorCode::unsupported, "The picture has too much detail for a still of this size");
}

/// Decodes the video from its start. For each wanted time (frame n at n / fps), keeps the newest decoded frame at or
/// before it, scales it so that it covers the size (with the pixel shape), and cuts the middle out.
Result<std::vector<RgbFrame>> read_video_frames(const std::filesystem::path& file, const VideoFrameRequest& request,
                                                const std::atomic<bool>* cancel) {
    if (request.fps <= 0.0 || request.width == 0 || request.height == 0) {
        return fail(ErrorCode::invalid_argument, "The frame rate and the size must be more than 0");
    }
    const std::string url = path_to_utf8(file);
    AVFormatContext* raw = nullptr;
    if (const int rc = avformat_open_input(&raw, url.c_str(), nullptr, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open " + url);
    }
    InputPtr input(raw);
    if (const int rc = avformat_find_stream_info(raw, nullptr); rc < 0) {
        return av_fail(rc, "Cannot read " + url);
    }
    const int index = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (index < 0) {
        return fail(ErrorCode::parse, url + " has no video");
    }
    AVStream* st = raw->streams[index];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (codec == nullptr) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot decode the video of " + url);
    }
    CodecPtr ctx(avcodec_alloc_context3(codec));
    FramePtr frame(av_frame_alloc());
    PacketPtr packet(av_packet_alloc());
    if (!ctx || !frame || !packet) {
        return fail(ErrorCode::internal, "Out of memory for FFmpeg");
    }
    avcodec_parameters_to_context(ctx.get(), st->codecpar);
    if (const int rc = avcodec_open2(ctx.get(), codec, nullptr); rc < 0) {
        return av_fail(rc, "Cannot open the video decoder of " + url);
    }
    const f64 time_base = av_q2d(st->time_base);
    const f64 start = st->start_time != AV_NOPTS_VALUE ? static_cast<f64>(st->start_time) * time_base : 0.0;
    const f64 from = static_cast<f64>(std::max<s64>(0, request.start)) / kDvdTicksPerSecond;
    // A seek can land after the time (a program stream seeks by bytes): seek earlier each time the first frame comes
    // after the start, and at last to the start of the file.
    static constexpr std::array<f64, 3> kBackoff{1.0, 10.0, -1.0};
    usize backoff = 0;
    bool check_seek = false;
    /// Seeks to the back-off before the start time, or to the start of the file.
    auto seek = [&]() {
        const f64 at = kBackoff[backoff] < 0.0 ? 0.0 : std::max(0.0, from - kBackoff[backoff]);
        av_seek_frame(raw, index, static_cast<s64>((start + at) / time_base), AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(ctx.get());
        check_seek = at > 0.0;
    };
    if (from > 0.0) {
        seek();
    }
    SwsPtr sws;
    std::vector<u8> scaled;
    std::vector<RgbFrame> frames;
    std::optional<RgbFrame> newest;
    f64 last_time = 0.0;

    /// Scales the decoded frame to cover the size, and gives the middle part.
    auto convert = [&](const AVFrame& f) -> Result<RgbFrame> {
        f64 display_width = f.width;
        if (f.sample_aspect_ratio.num > 0 && f.sample_aspect_ratio.den > 0) {
            display_width *= av_q2d(f.sample_aspect_ratio);
        }
        const f64 scale = std::max(static_cast<f64>(request.width) / display_width,
                                   static_cast<f64>(request.height) / static_cast<f64>(f.height));
        const int sw = std::max(static_cast<int>(request.width), static_cast<int>(std::lround(display_width * scale)));
        const int sh = std::max(static_cast<int>(request.height), static_cast<int>(std::lround(f.height * scale)));
        sws.reset(sws_getCachedContext(sws.release(), f.width, f.height, static_cast<AVPixelFormat>(f.format), sw, sh,
                                       AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr));
        if (!sws) {
            return fail(ErrorCode::unsupported, "FFmpeg cannot scale the video of " + url);
        }
        scaled.resize(static_cast<usize>(sw) * static_cast<usize>(sh) * 3);
        u8* dst[4] = {scaled.data(), nullptr, nullptr, nullptr};
        const int dst_linesize[4] = {sw * 3, 0, 0, 0};
        sws_scale(sws.get(), f.data, f.linesize, 0, f.height, dst, dst_linesize);
        RgbFrame out{request.width, request.height, {}};
        out.pixels.resize(static_cast<usize>(out.width) * out.height * 3);
        const usize x0 = static_cast<usize>(sw - static_cast<int>(request.width)) / 2;
        const usize y0 = static_cast<usize>(sh - static_cast<int>(request.height)) / 2;
        for (u32 y = 0; y < request.height; ++y) {
            std::memcpy(&out.pixels[static_cast<usize>(y) * out.width * 3],
                        &scaled[((y0 + y) * static_cast<usize>(sw) + x0) * 3], static_cast<usize>(out.width) * 3);
        }
        return out;
    };

    bool sent_end = false;
    while (frames.size() < request.max_frames) {
        if (cancel != nullptr && cancel->load()) {
            return stopped();
        }
        const int rc = avcodec_receive_frame(ctx.get(), frame.get());
        if (rc == 0) {
            const s64 pts = frame->best_effort_timestamp;
            const f64 time = pts == AV_NOPTS_VALUE ? last_time : static_cast<f64>(pts) * time_base - start - from;
            last_time = time;
            if (check_seek) {
                check_seek = false;
                if (time > 1e-6 && backoff + 1 < kBackoff.size()) {
                    ++backoff;  // The seek went past the start time.
                    seek();
                    continue;
                }
            }
            if (time < -1e-6) {
                auto early = convert(*frame);  // Before the start: the seek went to the key frame before it.
                if (!early.ok()) {
                    return early.error();
                }
                newest = std::move(early).value();
                continue;
            }
            // Each wanted time before this frame gets the newest frame before it.
            while (newest && frames.size() < request.max_frames &&
                   static_cast<f64>(frames.size()) / request.fps < time - 1e-6) {
                frames.push_back(*newest);
            }
            auto converted = convert(*frame);
            if (!converted.ok()) {
                return converted.error();
            }
            newest = std::move(converted).value();
            if (frames.empty() && time > 0.0) {
                frames.push_back(*newest);  // The first frame starts a little late.
            }
            continue;
        }
        if (rc == AVERROR_EOF) {
            break;
        }
        if (rc != AVERROR(EAGAIN)) {
            return av_fail(rc, "Cannot decode the video of " + url);
        }
        if (sent_end) {
            break;
        }
        if (av_read_frame(raw, packet.get()) < 0) {
            avcodec_send_packet(ctx.get(), nullptr);
            sent_end = true;
            continue;
        }
        if (packet->stream_index == index) {
            avcodec_send_packet(ctx.get(), packet.get());
        }
        av_packet_unref(packet.get());
    }
    // The last frame shows until the end of its time.
    if (newest && frames.size() < request.max_frames &&
        static_cast<f64>(frames.size()) / request.fps <= last_time + 1e-6) {
        frames.push_back(*newest);
    }
    if (frames.empty()) {
        return fail(ErrorCode::parse, "The video " + url + " gave no frames");
    }
    return frames;
}

}  // namespace dc::media

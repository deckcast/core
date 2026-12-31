// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/video_reader.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "ffmpeg.hpp"

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace dc::media {

using namespace detail;

namespace {

using SteadyClock = std::chrono::steady_clock;

/// The frame time to use when an input gives no frame rate, in seconds.
constexpr f64 kDefaultFrameTime = 1.0 / 25.0;
/// How much of a live stream FFmpeg examines before it starts, in microseconds and in bytes.
constexpr s64 kLiveAnalyzeTime = 1000000;
constexpr s64 kLiveProbeBytes = 1000000;
#ifdef __APPLE__
/// The buffer of the system for a UDP stream: more than one second of a stream of 25 Mbit/s. macOS permits 7 MB.
constexpr s64 kUdpBufferBytes = 4 * 1024 * 1024;
#endif

/// Gives the pixel shape of a size, 1 when it is not known.
f64 pixel_shape(AVRational shape) noexcept {
    return shape.num > 0 && shape.den > 0 ? av_q2d(shape) : 1.0;
}

/// Gives the swscale number of the colour matrix of a frame. A frame that does not name its matrix gets BT.709 for
/// HD sizes and BT.601 for smaller sizes, as TVs do.
int color_matrix(const AVFrame& frame) noexcept {
    switch (frame.colorspace) {
        case AVCOL_SPC_BT709: return SWS_CS_ITU709;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: return SWS_CS_ITU601;
        case AVCOL_SPC_SMPTE240M: return SWS_CS_SMPTE240M;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL: return SWS_CS_BT2020;
        default: return frame.height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    }
}

/// Makes the options for an address. Returns nullptr when it needs none. The caller frees them.
///
/// FFmpeg receives UDP on a thread of its own, and cancels that thread when the stream closes. On macOS, the thread can
/// miss the cancel and wait for the next packet, so the close of a silent stream does not return. Without the thread,
/// the system keeps the packets that wait, so it gets a larger buffer. Options in the address have priority.
AVDictionary* network_options([[maybe_unused]] const std::string& url) {
    AVDictionary* options = nullptr;
#ifdef __APPLE__
    if (url.starts_with("udp:")) {
        av_dict_set_int(&options, "fifo_size", 0, 0);
        av_dict_set_int(&options, "buffer_size", kUdpBufferBytes, 0);
    }
#endif
    return options;
}

/// Copies frames of a hardware decoder to normal memory. The decoder has a small number of buffers and stops when they
/// are all in use, and the processor reads them slowly.
class FrameCopier {
public:
    /// Copies the pixels, the time and the colours. Returns nullptr when there is no memory.
    std::shared_ptr<AVFrame> copy(const AVFrame& from) {
        const auto format = static_cast<AVPixelFormat>(from.format);
        const int size = av_image_get_buffer_size(format, from.width, from.height, kAlign);
        if (size <= 0) {
            return nullptr;
        }
        if (!pool_ || size != size_) {
            pool_.reset(av_buffer_pool_init(static_cast<usize>(size), nullptr));
            size_ = size;
        }
        std::shared_ptr<AVFrame> to(av_frame_alloc(), FrameFreer{});
        if (!pool_ || !to) {
            return nullptr;
        }
        to->buf[0] = av_buffer_pool_get(pool_.get());
        if (to->buf[0] == nullptr) {
            return nullptr;
        }
        to->format = from.format;
        to->width = from.width;
        to->height = from.height;
        av_image_fill_arrays(to->data, to->linesize, to->buf[0]->data, format, from.width, from.height, kAlign);
        const bool copied = av_frame_copy(to.get(), &from) >= 0 && av_frame_copy_props(to.get(), &from) >= 0;
        return copied ? to : nullptr;
    }

private:
    /// The alignment of the rows, for the vector code of FFmpeg.
    static constexpr int kAlign = 64;
    /// Frees a pool when its last buffer comes back.
    struct PoolFreer {
        /// Gives the pool back.
        void operator()(AVBufferPool* p) const noexcept { av_buffer_pool_uninit(&p); }
    };
    std::unique_ptr<AVBufferPool, PoolFreer> pool_;
    int size_{0};
};

}  // namespace

// --- VideoFrame ---------------------------------------------------------------------------

/// Gives the width.
u32 VideoFrame::width() const noexcept {
    return frame_ ? static_cast<u32>(frame_->width) : 0;
}

/// Gives the height.
u32 VideoFrame::height() const noexcept {
    return frame_ ? static_cast<u32>(frame_->height) : 0;
}

/// Gives the shape on the screen.
f64 VideoFrame::display_aspect() const noexcept {
    return frame_ && frame_->height > 0
               ? static_cast<f64>(frame_->width) * pixel_shape(frame_->sample_aspect_ratio) / frame_->height
               : 0.0;
}

/// Gives the planes of the two 8-bit 4:2:0 formats. They are the same, but one has the full range.
std::optional<VideoPlanes> VideoFrame::planes() const noexcept {
    if (!frame_ || (frame_->format != AV_PIX_FMT_YUV420P && frame_->format != AV_PIX_FMT_YUVJ420P)) {
        return std::nullopt;
    }
    VideoPlanes out;
    for (usize i = 0; i < out.data.size(); ++i) {
        if (frame_->linesize[i] <= 0) {
            return std::nullopt;  // Rows from the bottom.
        }
        out.data[i] = frame_->data[i];
        out.stride[i] = static_cast<usize>(frame_->linesize[i]);
    }
    out.width = width();
    out.height = height();
    const int matrix = color_matrix(*frame_);
    out.matrix = matrix == SWS_CS_ITU601   ? VideoMatrix::bt601
                 : matrix == SWS_CS_BT2020 ? VideoMatrix::bt2020
                                           : VideoMatrix::bt709;
    out.full_range = frame_->format == AV_PIX_FMT_YUVJ420P || frame_->color_range == AVCOL_RANGE_JPEG;
    return out;
}

// --- VideoReader --------------------------------------------------------------------------

/// The FFmpeg objects and the state of a reader.
struct VideoReader::Impl {
    VideoReaderOptions options;
    VideoStreamInfo info;
    std::string url;
    InputPtr input;
    CodecPtr codec;
    PacketPtr packet{av_packet_alloc()};
    int index{-1};
    f64 time_base{0.0};
    f64 start{0.0};                    ///< The time stamp of the start of the input, in seconds.
    f64 loop_offset{0.0};              ///< The length of the loops that are complete, in seconds.
    f64 next_time{0.0};                ///< The end of the last frame, for frames with no time stamp.
    std::optional<f64> skip_to;        ///< After a seek: frames that end before this time are not given.
    f64 seek_margin{0.0};              ///< How long before skip_to the input started to read, in seconds.
    bool draining{false};              ///< The input ended and the decoder gives its last frames.
    bool frame_since_start{false};     ///< A frame came since the last start, so a loop can make progress.
    bool hardware{false};              ///< The decoder is the hardware of the board.
    FrameCopier copier;                ///< For the frames of the hardware.
    SteadyClock::time_point deadline;  ///< When the current call must stop to wait.

    /// Tells if the caller cancelled.
    [[nodiscard]] bool cancelled() const noexcept {
        return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed);
    }

    /// Starts the time limit of one operation.
    void start_timer() noexcept { deadline = SteadyClock::now() + options.timeout; }

    /// Tells FFmpeg to stop a call that waits: the caller cancelled or the time limit passed.
    static int interrupt(void* self) noexcept {
        const auto& s = *static_cast<const Impl*>(self);
        return s.cancelled() || SteadyClock::now() >= s.deadline ? 1 : 0;
    }

    /// Makes the error of a call that failed. It names the cancel and the time limit as the cause when they apply.
    [[nodiscard]] Error failure(int code, const std::string& what) const {
        if (cancelled()) {
            return fail(ErrorCode::conflict, "The read of " + url + " was stopped");
        }
        if (code == AVERROR_EXIT) {
            return fail(ErrorCode::io, "No data came from " + url);
        }
        return av_fail(code, what + " " + url);
    }

    /// Opens a decoder for the stream. Returns 0 or the error of FFmpeg.
    int open_decoder(const AVCodec& decoder) {
        AVStream& stream = *input->streams[index];
        codec.reset(avcodec_alloc_context3(&decoder));
        if (!codec) {
            return AVERROR(ENOMEM);
        }
        avcodec_parameters_to_context(codec.get(), stream.codecpar);
        codec->pkt_timebase = stream.time_base;
        codec->thread_count = options.threads;
        return avcodec_open2(codec.get(), &decoder, nullptr);
    }

    /// Opens the decoder of the hardware when the options ask for it and the board has one, or else the given decoder.
    Result<void> choose_decoder(const AVCodec& software) {
        if (options.hardware) {
            const std::string name = std::string(avcodec_get_name(software.id)) + "_v4l2m2m";
            const AVCodec* const found = avcodec_find_decoder_by_name(name.c_str());
            hardware = found != nullptr && open_decoder(*found) == 0;
        }
        if (!hardware) {
            if (const int rc = open_decoder(software); rc < 0) {
                return failure(rc, "Cannot open the video decoder of");
            }
        }
        info.decoder = codec->codec->name;
        return {};
    }

    /// Removes the frames in the decoder after a move. The V4L2 decoder of FFmpeg cannot do this after the end of the
    /// input, so it opens again.
    Result<void> clear_decoder() {
        if (!hardware) {
            avcodec_flush_buffers(codec.get());
            return {};
        }
        const AVCodec& decoder = *codec->codec;
        codec.reset();  // The board can have only a small number of decoders.
        const int rc = open_decoder(decoder);
        return rc < 0 ? Result<void>(failure(rc, "Cannot open the video decoder of")) : Result<void>{};
    }

    /// Moves the input to a time in seconds from its start, and removes the state of the decoder.
    Result<void> move_to(f64 seconds) {
        start_timer();
        // MPEG streams have no index, and a move to the first time stamp can miss the first key frame. The first byte
        // is always correct for them.
        const bool no_index = (input->iformat->flags & AVFMT_TS_DISCONT) != 0;
        const int rc = seconds <= 0.0 && no_index
                           ? av_seek_frame(input.get(), -1, 0, AVSEEK_FLAG_BYTE)
                           : av_seek_frame(input.get(), index,
                                           static_cast<s64>(std::floor((start + std::max(0.0, seconds)) / time_base)),
                                           AVSEEK_FLAG_BACKWARD);
        if (rc < 0) {
            return failure(rc, "Cannot move in");
        }
        if (auto cleared = clear_decoder(); !cleared.ok()) {
            return cleared.error();
        }
        draining = false;
        frame_since_start = false;
        return {};
    }

    /// After a seek, tells if a frame that starts at a time is too late: the seek went to a place after the key frame.
    [[nodiscard]] bool missed_target(f64 time) const noexcept {
        return skip_to && time > *skip_to + 1e-3 && seek_margin < *skip_to;
    }

    /// Starts the seek again from an earlier place: 1 s before the target, then 2 s, 4 s and so on.
    Result<void> seek_earlier() {
        seek_margin = seek_margin > 0.0 ? seek_margin * 2.0 : 1.0;
        return move_to(*skip_to - seek_margin);
    }

    /// Reads packets until one goes to the decoder, or until the end of the input.
    Result<void> feed() {
        for (;;) {
            const int rc = av_read_frame(input.get(), packet.get());
            if (rc == AVERROR_EOF) {
                draining = true;
                avcodec_send_packet(codec.get(), nullptr);
                return {};
            }
            if (rc == AVERROR(EAGAIN)) {
                continue;
            }
            if (rc < 0) {
                return failure(rc, "Cannot read");
            }
            const bool ours = packet->stream_index == index;
            if (ours) {
                (void)avcodec_send_packet(codec.get(), packet.get());  // Damaged data: the next packet can be good.
            }
            av_packet_unref(packet.get());
            if (ours) {
                return {};
            }
        }
    }

    /// Gives the pixel shape of a frame. Some containers, such as Matroska, have it only in the container.
    [[nodiscard]] AVRational shape_of(AVStream& stream, AVFrame* frame) const {
        return av_guess_sample_aspect_ratio(input.get(), &stream, frame);
    }

    /// Fills the info from the stream.
    void describe(AVStream& stream) {
        const AVCodecParameters& p = *stream.codecpar;
        info.codec = avcodec_get_name(p.codec_id);
        info.width = static_cast<u32>(p.width);
        info.height = static_cast<u32>(p.height);
        const AVRational rate = stream.avg_frame_rate.num > 0 ? stream.avg_frame_rate : stream.r_frame_rate;
        info.frame_rate = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0.0;
        info.display_aspect =
            p.height > 0 ? static_cast<f64>(p.width) * pixel_shape(shape_of(stream, nullptr)) / p.height : 0.0;
        info.duration = input->duration > 0 ? static_cast<f64>(input->duration) / AV_TIME_BASE : 0.0;
    }
};

/// Keeps the state.
VideoReader::VideoReader(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

/// Closes the input.
VideoReader::~VideoReader() = default;

/// Opens a file through its UTF-8 name. The "file:" prefix stops FFmpeg from reading a name such as "a:b.mp4" as a
/// protocol.
Result<std::unique_ptr<VideoReader>> VideoReader::open(const std::filesystem::path& file,
                                                       const VideoReaderOptions& options) {
    return open_url("file:" + path_to_utf8(file), options);
}

/// Opens the input, finds the video and opens its decoder.
Result<std::unique_ptr<VideoReader>> VideoReader::open_url(const std::string& url, const VideoReaderOptions& options) {
    auto impl = std::make_unique<Impl>();
    Impl& s = *impl;
    s.options = options;
    s.url = url.starts_with("file:") ? url.substr(5) : url;
    AVFormatContext* raw = avformat_alloc_context();
    if (raw == nullptr || !s.packet) {
        avformat_free_context(raw);
        return fail(ErrorCode::internal, "Out of memory for FFmpeg");
    }
    raw->interrupt_callback = {&Impl::interrupt, &s};
    if (options.live) {
        raw->max_analyze_duration = kLiveAnalyzeTime;
        raw->probesize = kLiveProbeBytes;
    }
    s.start_timer();
    AVDictionary* network = network_options(url);
    const int rc = avformat_open_input(&raw, url.c_str(), nullptr, &network);
    av_dict_free(&network);  // It has the options that FFmpeg did not use.
    if (rc < 0) {
        return s.failure(rc, "Cannot open");  // avformat_open_input freed raw.
    }
    s.input.reset(raw);
    if (const int found = avformat_find_stream_info(raw, nullptr); found < 0) {
        return s.failure(found, "Cannot read the streams of");
    }
    const AVCodec* decoder = nullptr;
    s.index = av_find_best_stream(raw, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (s.index < 0) {
        // The same call fails when the time limit cuts the analysis of a live stream short.
        return s.index == AVERROR_DECODER_NOT_FOUND ? s.failure(s.index, "Cannot decode the video of")
                                                    : fail(ErrorCode::parse, s.url + " has no video");
    }
    // The other streams (for example the sound) are not needed, so FFmpeg does not have to give them.
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        raw->streams[i]->discard = static_cast<int>(i) == s.index ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    AVStream& stream = *raw->streams[s.index];
    if (auto opened = s.choose_decoder(*decoder); !opened.ok()) {
        return opened.error();
    }
    s.time_base = av_q2d(stream.time_base);
    s.start = stream.start_time != AV_NOPTS_VALUE ? static_cast<f64>(stream.start_time) * s.time_base : 0.0;
    s.describe(stream);
    return std::unique_ptr<VideoReader>(new VideoReader(std::move(impl)));
}

/// Gives the info.
const VideoStreamInfo& VideoReader::info() const noexcept {
    return impl_->info;
}

/// Asks the decoder for a frame, and gives it data until a frame comes.
Result<VideoFrame> VideoReader::read() {
    Impl& s = *impl_;
    s.start_timer();
    for (;;) {
        std::shared_ptr<AVFrame> frame(av_frame_alloc(), FrameFreer{});
        if (!frame) {
            return fail(ErrorCode::internal, "Out of memory for FFmpeg");
        }
        const int rc = avcodec_receive_frame(s.codec.get(), frame.get());
        if (rc == 0) {
            VideoFrame out;
            frame->sample_aspect_ratio = s.shape_of(*s.input->streams[s.index], frame.get());
            const s64 pts = frame->best_effort_timestamp;
            const f64 regular = s.info.frame_rate > 0.0 ? 1.0 / s.info.frame_rate : kDefaultFrameTime;
            out.duration_ = frame->duration > 0 ? static_cast<f64>(frame->duration) * s.time_base : regular;
            out.time_ =
                pts == AV_NOPTS_VALUE ? s.next_time : static_cast<f64>(pts) * s.time_base - s.start + s.loop_offset;
            s.next_time = out.time_ + out.duration_;
            s.frame_since_start = true;
            if (s.missed_target(out.time_)) {
                if (auto moved = s.seek_earlier(); !moved.ok()) {
                    return moved.error();
                }
                continue;
            }
            if (s.skip_to && s.next_time <= *s.skip_to + 1e-6) {
                continue;  // The seek went to the key frame before the target.
            }
            s.skip_to.reset();
            if (s.hardware) {
                frame = s.copier.copy(*frame);
                if (!frame) {
                    return fail(ErrorCode::internal, "Out of memory for FFmpeg");
                }
            }
            out.frame_ = std::move(frame);
            return out;
        }
        if (rc == AVERROR_EOF) {
            if (!s.options.looping || !s.frame_since_start) {
                return VideoFrame{};
            }
            if (auto moved = s.move_to(0.0); !moved.ok()) {
                return moved.error();
            }
            s.loop_offset = s.next_time;
            continue;
        }
        if (rc != AVERROR(EAGAIN) && rc != AVERROR_INVALIDDATA) {
            return s.failure(rc, "Cannot decode the video of");
        }
        if (s.cancelled()) {
            return s.failure(AVERROR_EXIT, "Cannot read");
        }
        if (!s.draining) {
            if (auto fed = s.feed(); !fed.ok()) {
                return fed.error();
            }
        }
    }
}

/// Goes to the key frame before the time, and marks the frames before the time to be skipped.
Result<void> VideoReader::seek(f64 seconds) {
    Impl& s = *impl_;
    seconds = std::max(0.0, seconds);
    if (auto moved = s.move_to(seconds); !moved.ok()) {
        return moved.error();
    }
    s.loop_offset = 0.0;
    s.next_time = seconds;
    s.seek_margin = 0.0;
    s.skip_to = seconds;
    return {};
}

// --- VideoScaler --------------------------------------------------------------------------

/// The swscale context and the colour settings that it has.
struct VideoScaler::Impl {
    /// Frees a scaler.
    struct SwsFreer {
        /// Frees the scaler.
        void operator()(SwsContext* p) const noexcept { sws_freeContext(p); }
    };
    std::unique_ptr<SwsContext, SwsFreer> sws;
};

/// Makes a scaler with no tables.
VideoScaler::VideoScaler() : impl_(std::make_unique<Impl>()) {}
/// Frees the tables.
VideoScaler::~VideoScaler() = default;
/// Moves the tables.
VideoScaler::VideoScaler(VideoScaler&&) noexcept = default;
/// Moves the tables.
VideoScaler& VideoScaler::operator=(VideoScaler&&) noexcept = default;

/// Converts the frame with swscale.
Result<void> VideoScaler::scale(const VideoFrame& frame, const RgbaTarget& target) {
    if (!frame || target.width == 0 || target.height == 0 || target.stride < static_cast<usize>(target.width) * 4 ||
        target.bytes.size() < target.stride * (target.height - 1) + static_cast<usize>(target.width) * 4) {
        return fail(ErrorCode::invalid_argument, "The frame or the target of the video is not valid");
    }
    const AVFrame& f = *frame.frame_;
    const int width = static_cast<int>(target.width);
    const int height = static_cast<int>(target.height);
    const bool same_size = f.width == width && f.height == height;
    // Without accurate rounding, each source row that goes into a target row makes the picture a little darker.
    SwsContext* const old = impl_->sws.release();
    impl_->sws.reset(sws_getCachedContext(old, f.width, f.height, static_cast<AVPixelFormat>(f.format), width, height,
                                          AV_PIX_FMT_RGBA, same_size ? SWS_POINT : SWS_BILINEAR | SWS_ACCURATE_RND,
                                          nullptr, nullptr, nullptr));
    if (!impl_->sws) {
        return fail(ErrorCode::unsupported, "FFmpeg cannot convert this video frame");
    }
    // Contrast and saturation of 1.0 in 16.16 fixed point: no change of the picture. The call does nothing when the
    // settings are the same as before.
    constexpr int kOne = 1 << 16;
    (void)sws_setColorspaceDetails(impl_->sws.get(), sws_getCoefficients(color_matrix(f)),
                                   f.color_range == AVCOL_RANGE_JPEG ? 1 : 0, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
                                   kOne, kOne);
    u8* const planes[4] = {target.bytes.data(), nullptr, nullptr, nullptr};
    const int strides[4] = {static_cast<int>(target.stride), 0, 0, 0};
    if (sws_scale(impl_->sws.get(), f.data, f.linesize, 0, f.height, planes, strides) <= 0) {
        return fail(ErrorCode::internal, "FFmpeg did not convert the video frame");
    }
    return {};
}

}  // namespace dc::media

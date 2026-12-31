// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/video_writer.hpp>

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/formats/pcm.hpp>

#include <algorithm>
#include <cstring>

#include "ffmpeg.hpp"

namespace dc::media {

using namespace detail;

namespace {

/// The FFmpeg names of a kind of file.
struct KindNames {
    const char* encoder;
    const char* muxer;
    const char* extension;
};

/// Gives the FFmpeg names of a kind of file.
constexpr KindNames names_of(VideoFileKind kind) noexcept {
    return kind == VideoFileKind::prores ? KindNames{"prores_ks", "mov", ".mov"}
                                         : KindNames{"ffv1", "matroska", ".mkv"};
}

/// Copies one plane of a picture to a frame.
void copy_plane(const std::vector<u16>& from, u32 width, u32 height, AVFrame* to, int plane) noexcept {
    for (u32 row = 0; row < height; ++row) {
        std::memcpy(to->data[plane] + static_cast<std::ptrdiff_t>(row) * to->linesize[plane],
                    from.data() + usize{row} * width, usize{width} * sizeof(u16));
    }
}

}  // namespace

/// Gives .mkv or .mov.
const char* file_extension(VideoFileKind kind) noexcept {
    return names_of(kind).extension;
}

/// The state of a writer.
struct VideoWriter::Impl {
    /// One sound track. The samples are PCM, so they need no encoder.
    struct Sound {
        VideoSoundTrack settings;
        AVStream* stream{nullptr};
        s64 frames{0};  ///< The sample frames in the file.
    };

    VideoWriterOptions options;
    OutputPtr output;
    CodecPtr codec;
    FramePtr frame{av_frame_alloc()};
    PacketPtr packet{av_packet_alloc()};
    AVStream* stream{nullptr};
    std::vector<Sound> sound;
    s64 pictures{0};
    bool finished{false};

    /// Closes the file.
    ~Impl() {
        if (output) {
            avio_closep(&output->pb);
        }
    }

    /// Writes the packets that the encoder has.
    Result<void> drain() {
        for (;;) {
            int rc = avcodec_receive_packet(codec.get(), packet.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return {};
            }
            if (rc >= 0) {
                packet->duration = 1;
                av_packet_rescale_ts(packet.get(), codec->time_base, stream->time_base);
                packet->stream_index = stream->index;
                rc = av_interleaved_write_frame(output.get(), packet.get());
            }
            if (rc < 0) {
                return av_fail(rc, "Cannot write the video");
            }
        }
    }
};

/// Keeps the state.
VideoWriter::VideoWriter(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
/// The state closes the FFmpeg objects.
VideoWriter::~VideoWriter() = default;

/// Checks the settings, opens the encoder and the container, and writes the header.
Result<std::unique_ptr<VideoWriter>> VideoWriter::create(const std::filesystem::path& file,
                                                         const VideoWriterOptions& options) {
    if (options.width == 0 || options.width % 2 != 0 || options.height == 0 || options.rate_num == 0 ||
        options.rate_den == 0 || !(options.pixel_aspect > 0.0)) {
        return fail(ErrorCode::invalid_argument, "The size or the rate of the video is not valid");
    }
    for (const VideoSoundTrack& track : options.sound) {
        if (track.rate == 0 || track.channels == 0 || (track.bits != 16 && track.bits != 24)) {
            return fail(ErrorCode::invalid_argument, "The format of a sound track is not valid");
        }
    }
    const KindNames names = names_of(options.kind);
    const AVCodec* encoder = avcodec_find_encoder_by_name(names.encoder);
    if (encoder == nullptr) {
        return fail(ErrorCode::unsupported, std::string("This FFmpeg build has no encoder ") + names.encoder);
    }
    auto impl = std::make_unique<Impl>();
    impl->options = options;
    const std::string url = path_to_utf8(file);
    AVFormatContext* raw = nullptr;
    int rc = avformat_alloc_output_context2(&raw, nullptr, names.muxer, url.c_str());
    impl->output.reset(raw);
    impl->codec.reset(avcodec_alloc_context3(encoder));
    if (rc < 0 || !impl->codec || !impl->frame || !impl->packet) {
        return fail(ErrorCode::internal, "Cannot make the video container");
    }

    AVCodecContext* ctx = impl->codec.get();
    ctx->width = static_cast<int>(options.width);
    ctx->height = static_cast<int>(options.height);
    ctx->pix_fmt = AV_PIX_FMT_YUV422P10LE;
    ctx->time_base = AVRational{static_cast<int>(options.rate_den), static_cast<int>(options.rate_num)};
    ctx->framerate = AVRational{static_cast<int>(options.rate_num), static_cast<int>(options.rate_den)};
    ctx->sample_aspect_ratio = av_d2q(options.pixel_aspect, 10000);
    ctx->color_range = AVCOL_RANGE_MPEG;
    ctx->color_primaries = options.lines_525 ? AVCOL_PRI_SMPTE170M : AVCOL_PRI_BT470BG;
    ctx->color_trc = AVCOL_TRC_SMPTE170M;
    ctx->colorspace = options.lines_525 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT470BG;
    ctx->chroma_sample_location = AVCHROMA_LOC_LEFT;
    // The rows of both fields are in the order of the picture, so the top field is always first in the file.
    ctx->field_order = options.top_field_first ? AV_FIELD_TT : AV_FIELD_TB;
    ctx->flags |= AV_CODEC_FLAG_INTERLACED_DCT;
    ctx->thread_count = options.threads;
    if ((impl->output->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    AVDictionary* settings = nullptr;
    if (options.kind == VideoFileKind::ffv1) {
        // Version 3 of FFV1 has a checksum for each slice, and the slices let the encoder use more threads.
        av_dict_set(&settings, "level", "3", 0);
        av_dict_set(&settings, "slices", "16", 0);
        av_dict_set(&settings, "slicecrc", "1", 0);
        av_dict_set(&settings, "coder", "range_tab", 0);  // The other coder takes only 8 bits.
        ctx->gop_size = 1;
    } else {
        av_dict_set(&settings, "profile", "hq", 0);
        av_dict_set(&settings, "vendor", "apl0", 0);
    }
    rc = avcodec_open2(ctx, encoder, &settings);
    av_dict_free(&settings);
    if (rc < 0) {
        return av_fail(rc, "Cannot open the video encoder");
    }

    impl->stream = avformat_new_stream(impl->output.get(), nullptr);
    if (impl->stream == nullptr) {
        return fail(ErrorCode::internal, "Cannot add the video stream");
    }
    impl->stream->time_base = ctx->time_base;
    impl->stream->avg_frame_rate = ctx->framerate;
    impl->stream->sample_aspect_ratio = ctx->sample_aspect_ratio;
    if (rc = avcodec_parameters_from_context(impl->stream->codecpar, ctx); rc < 0) {
        return av_fail(rc, "Cannot set the video stream");
    }
    for (const VideoSoundTrack& track : options.sound) {
        AVStream* stream = avformat_new_stream(impl->output.get(), nullptr);
        if (stream == nullptr) {
            return fail(ErrorCode::internal, "Cannot add a sound stream");
        }
        stream->time_base = AVRational{1, static_cast<int>(track.rate)};
        AVCodecParameters* parameters = stream->codecpar;
        parameters->codec_type = AVMEDIA_TYPE_AUDIO;
        parameters->codec_id = track.bits == 24 ? AV_CODEC_ID_PCM_S24LE : AV_CODEC_ID_PCM_S16LE;
        parameters->format = track.bits == 24 ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
        parameters->sample_rate = static_cast<int>(track.rate);
        parameters->bits_per_coded_sample = track.bits;
        parameters->block_align = track.channels * track.bits / 8;
        parameters->bit_rate = s64{track.rate} * parameters->block_align * 8;
        av_channel_layout_default(&parameters->ch_layout, track.channels);
        if (!track.name.empty()) {
            av_dict_set(&stream->metadata, "title", track.name.c_str(), 0);
        }
        impl->sound.push_back({track, stream, 0});
    }
    for (const auto& [key, value] : options.tags) {
        av_dict_set(&impl->output->metadata, key.c_str(), value.c_str(), 0);
    }

    impl->frame->width = ctx->width;
    impl->frame->height = ctx->height;
    impl->frame->format = ctx->pix_fmt;
    if (rc = av_frame_get_buffer(impl->frame.get(), 0); rc < 0) {
        return av_fail(rc, "Cannot get memory for the picture");
    }
    if (rc = avio_open(&impl->output->pb, url.c_str(), AVIO_FLAG_WRITE); rc < 0) {
        return av_fail(rc, "Cannot create " + url);
    }
    if (rc = avformat_write_header(impl->output.get(), nullptr); rc < 0) {
        return av_fail(rc, "Cannot write the file header");
    }
    return std::unique_ptr<VideoWriter>(new VideoWriter(std::move(impl)));
}

/// Copies the planes into a frame of FFmpeg and encodes it.
Result<void> VideoWriter::write_picture(const VideoPicture& picture) {
    Impl& s = *impl_;
    if (s.finished || picture.width != s.options.width || picture.height != s.options.height) {
        return fail(ErrorCode::invalid_argument, "The picture does not have the size of the video");
    }
    AVFrame* frame = s.frame.get();
    // The encoder can keep the last picture for its threads. The frame then gets new memory.
    int rc = av_frame_make_writable(frame);
    if (rc >= 0) {
        copy_plane(picture.y, picture.width, picture.height, frame, 0);
        copy_plane(picture.cb, picture.width / 2, picture.height, frame, 1);
        copy_plane(picture.cr, picture.width / 2, picture.height, frame, 2);
        frame->pts = s.pictures++;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 7, 100)
        frame->flags |= AV_FRAME_FLAG_INTERLACED;
        if (s.options.top_field_first) {
            frame->flags |= AV_FRAME_FLAG_TOP_FIELD_FIRST;
        }
#else
        frame->interlaced_frame = 1;
        frame->top_field_first = s.options.top_field_first ? 1 : 0;
#endif
        rc = avcodec_send_frame(s.codec.get(), frame);
    }
    if (rc < 0) {
        return av_fail(rc, "Cannot encode the picture");
    }
    return s.drain();
}

/// Changes the samples to whole numbers and writes one packet.
Result<void> VideoWriter::write_sound(usize track, std::span<const f32> interleaved) {
    Impl& s = *impl_;
    if (s.finished || track >= s.sound.size()) {
        return fail(ErrorCode::invalid_argument, "The video has no such sound track");
    }
    Impl::Sound& sound = s.sound[track];
    const usize frames = interleaved.size() / sound.settings.channels;
    if (frames == 0) {
        return {};
    }
    const usize bytes = sound.settings.bits / 8U;
    const usize samples = frames * sound.settings.channels;
    if (const int rc = av_new_packet(s.packet.get(), static_cast<int>(samples * bytes)); rc < 0) {
        return av_fail(rc, "Cannot get memory for the sound");
    }
    for (usize i = 0; i < samples; ++i) {
        const s32 value = formats::float_to_int(interleaved[i], sound.settings.bits);
        endian::put_le(s.packet->data + i * bytes, static_cast<u32>(value), bytes);
    }
    s.packet->pts = s.packet->dts = sound.frames;
    s.packet->duration = static_cast<s64>(frames);
    s.packet->flags |= AV_PKT_FLAG_KEY;
    s.packet->stream_index = sound.stream->index;
    av_packet_rescale_ts(s.packet.get(), AVRational{1, static_cast<int>(sound.settings.rate)}, sound.stream->time_base);
    sound.frames += static_cast<s64>(frames);
    if (const int rc = av_interleaved_write_frame(s.output.get(), s.packet.get()); rc < 0) {
        return av_fail(rc, "Cannot write the sound");
    }
    return {};
}

/// Empties the encoder and writes the index of the file.
Result<void> VideoWriter::finish() {
    Impl& s = *impl_;
    if (s.finished) {
        return {};
    }
    s.finished = true;
    if (const int rc = avcodec_send_frame(s.codec.get(), nullptr); rc < 0) {
        return av_fail(rc, "Cannot end the video");
    }
    if (auto done = s.drain(); !done) {
        return done;
    }
    if (const int rc = av_write_trailer(s.output.get()); rc < 0) {
        return av_fail(rc, "Cannot write the end of the file");
    }
    // The last bytes go to the disk here, so a full disk is an error of finish().
    if (const int rc = avio_closep(&s.output->pb); rc < 0) {
        return av_fail(rc, "Cannot close the file");
    }
    return {};
}

}  // namespace dc::media

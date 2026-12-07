// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal helpers for the FFmpeg C API: headers, owners for FFmpeg objects, and error text.

#include <deckcast/base/result.hpp>

#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace dc::media::detail {

/// Closes an input format context.
struct InputCloser {
    /// Closes the context.
    void operator()(AVFormatContext* p) const noexcept { avformat_close_input(&p); }
};

/// Frees an output format context. The caller closes its I/O first.
struct OutputFreer {
    /// Frees the context.
    void operator()(AVFormatContext* p) const noexcept { avformat_free_context(p); }
};

/// Frees a codec context.
struct CodecFreer {
    /// Frees the context.
    void operator()(AVCodecContext* p) const noexcept { avcodec_free_context(&p); }
};

/// Frees a resampler.
struct SwrFreer {
    /// Frees the resampler.
    void operator()(SwrContext* p) const noexcept { swr_free(&p); }
};

/// Frees a frame.
struct FrameFreer {
    /// Frees the frame.
    void operator()(AVFrame* p) const noexcept { av_frame_free(&p); }
};

/// Frees a packet.
struct PacketFreer {
    /// Frees the packet.
    void operator()(AVPacket* p) const noexcept { av_packet_free(&p); }
};

/// Frees an audio FIFO.
struct FifoFreer {
    /// Frees the FIFO.
    void operator()(AVAudioFifo* p) const noexcept { av_audio_fifo_free(p); }
};

using InputPtr = std::unique_ptr<AVFormatContext, InputCloser>;
using OutputPtr = std::unique_ptr<AVFormatContext, OutputFreer>;
using CodecPtr = std::unique_ptr<AVCodecContext, CodecFreer>;
using SwrPtr = std::unique_ptr<SwrContext, SwrFreer>;
using FramePtr = std::unique_ptr<AVFrame, FrameFreer>;
using PacketPtr = std::unique_ptr<AVPacket, PacketFreer>;
using FifoPtr = std::unique_ptr<AVAudioFifo, FifoFreer>;

/// Gives the FFmpeg text for an error code.
[[nodiscard]] inline std::string av_error_text(int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

/// Makes an Error from an FFmpeg error code, with what failed.
[[nodiscard]] inline Error av_fail(int code, const std::string& what) {
    const ErrorCode kind =
        code == AVERROR(ENOENT)       ? ErrorCode::not_found
        : code == AVERROR_INVALIDDATA ? ErrorCode::parse
        : code == AVERROR_DECODER_NOT_FOUND || code == AVERROR_ENCODER_NOT_FOUND || code == AVERROR_PATCHWELCOME
            ? ErrorCode::unsupported
            : ErrorCode::io;
    return fail(kind, what + ": " + av_error_text(code));
}

}  // namespace dc::media::detail

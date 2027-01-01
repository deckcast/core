// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Changes packets to frames, with one thread or with many. The functions work as avcodec_send_packet() and
/// avcodec_receive_frame() of FFmpeg.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <memory>

#include "ffmpeg.hpp"

namespace dc::media::detail {

/// The base of the decoders for packets.
class FrameDecoder {
public:
    /// Makes a decoder for a stream. It uses many threads only if each packet of the codec can be decoded alone.
    /// @param codec    The codec of the stream.
    /// @param stream   The stream.
    /// @param threads  The number of threads.
    static Result<std::unique_ptr<FrameDecoder>> create(const AVCodec& codec, const AVStream& stream, usize threads);

    /// Stops the work.
    virtual ~FrameDecoder() = default;
    FrameDecoder(const FrameDecoder&) = delete;
    FrameDecoder& operator=(const FrameDecoder&) = delete;

    /// Adds a packet.
    /// @param packet  The packet, or null at the end of the stream.
    /// @return  0, or an error code of FFmpeg.
    virtual int send(const AVPacket* packet) = 0;
    /// Gives the next frame, in the order of the packets.
    /// @param frame  Gets the frame.
    /// @return  0, AVERROR(EAGAIN) if it needs a packet, AVERROR_EOF after the last frame, or an error code.
    virtual int receive(AVFrame* frame) = 0;
    /// Removes all packets and frames. The caller uses this after a seek.
    virtual void flush() = 0;

    /// Gives the codec context, which has the form of the samples.
    [[nodiscard]] const AVCodecContext& context() const noexcept { return *context_; }

protected:
    /// Keeps the first codec context.
    explicit FrameDecoder(CodecPtr context) noexcept : context_(std::move(context)) {}

    CodecPtr context_;
};

}  // namespace dc::media::detail

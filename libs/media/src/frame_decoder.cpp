// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "frame_decoder.hpp"

#include <deckcast/base/object_pool.hpp>
#include <deckcast/base/thread_pool.hpp>

#include <chrono>
#include <deque>
#include <future>
#include <utility>
#include <vector>

namespace dc::media::detail {

namespace {

/// Opens a codec context for a stream.
/// @param codec   The codec.
/// @param stream  The stream.
Result<CodecPtr> open_context(const AVCodec& codec, const AVStream& stream) {
    CodecPtr context(avcodec_alloc_context3(&codec));
    if (!context) {
        return fail(ErrorCode::internal, "Out of memory for the FFmpeg decoder");
    }
    int rc = avcodec_parameters_to_context(context.get(), stream.codecpar);
    if (rc >= 0) {
        context->pkt_timebase = stream.time_base;
        rc = avcodec_open2(context.get(), &codec, nullptr);
    }
    if (rc < 0) {
        return av_fail(rc, "Cannot open the decoder");
    }
    return context;
}

/// Sends a packet. A damaged packet is not an error, because players continue after it.
/// @param context  The codec context.
/// @param packet   The packet, or null at the end.
int send_packet(AVCodecContext& context, const AVPacket* packet) {
    const int rc = avcodec_send_packet(&context, packet);
    return rc == AVERROR_INVALIDDATA ? 0 : rc;
}

/// Decodes on the thread of the caller.
class SerialFrameDecoder final : public FrameDecoder {
public:
    /// Keeps the codec context.
    explicit SerialFrameDecoder(CodecPtr context) noexcept : FrameDecoder(std::move(context)) {}

    /// See FrameDecoder::send().
    int send(const AVPacket* packet) override { return send_packet(*context_, packet); }
    /// See FrameDecoder::receive().
    int receive(AVFrame* frame) override { return avcodec_receive_frame(context_.get(), frame); }
    /// See FrameDecoder::flush().
    void flush() override { avcodec_flush_buffers(context_.get()); }
};

/// Decodes groups of packets on many threads. Each thread has its own codec context.
class ParallelFrameDecoder final : public FrameDecoder {
public:
    using Workers = ObjectPool<CodecPtr>;

    /// Starts the threads.
    /// @param context  The codec context that context() gives.
    /// @param workers  Gives a codec context to each thread.
    ParallelFrameDecoder(CodecPtr context, std::unique_ptr<Workers> workers)
        : FrameDecoder(std::move(context)), workers_(std::move(workers)), pool_(workers_->max()) {}

    /// Adds the packet to the open group, and starts the work when the group is full.
    int send(const AVPacket* packet) override {
        if (packet == nullptr) {
            start_group();
            ended_ = true;
            return 0;
        }
        PacketPtr copy(av_packet_clone(packet));
        if (!copy) {
            return AVERROR(ENOMEM);
        }
        packets_.push_back(std::move(copy));
        if (packets_.size() == kGroup) {
            start_group();
        }
        return 0;
    }

    /// Gives the frames of the oldest group. It waits only when each thread has work, or at the end.
    int receive(AVFrame* frame) override {
        while (frames_.empty()) {
            if (error_ < 0) {
                return error_;
            }
            if (groups_.empty()) {
                return ended_ ? AVERROR_EOF : AVERROR(EAGAIN);
            }
            if (!ended_ && groups_.size() < 2 * pool_.thread_count()) {
                return AVERROR(EAGAIN);
            }
            Group group = groups_.front().get();
            groups_.pop_front();
            error_ = group.error;
            frames_ = std::move(group.frames);
        }
        av_frame_move_ref(frame, frames_.front().get());
        frames_.pop_front();
        return 0;
    }

    /// Waits for the work and removes the results.
    void flush() override {
        packets_.clear();
        groups_.clear();
        pool_.wait_idle();
        frames_.clear();
        error_ = 0;
        ended_ = false;
    }

private:
    /// The packets of one job. A FLAC packet takes about 0.1 ms, so a group makes the cost of a job small.
    static constexpr usize kGroup = 32;

    /// The result of a job.
    struct Group {
        std::deque<FramePtr> frames;
        int error{0};
    };

    /// Gives the open group to the threads.
    void start_group() {
        if (packets_.empty()) {
            return;
        }
        // The library of Visual C++ needs jobs that it can copy, and it cannot copy the packets.
        auto packets = std::make_shared<const std::vector<PacketPtr>>(std::exchange(packets_, {}));
        groups_.push_back(pool_.submit([this, packets = std::move(packets)] { return decode(*packets); }));
    }

    /// Decodes the packets of a group.
    Group decode(const std::vector<PacketPtr>& packets) {
        Group group;
        const auto worker = workers_->acquire(std::chrono::milliseconds(0));  // There is one for each thread.
        if (!worker) {
            group.error = AVERROR(ENOMEM);
            return group;
        }
        AVCodecContext& context = **worker.value();
        for (const PacketPtr& packet : packets) {
            group.error = send_packet(context, packet.get());
            while (group.error == 0) {
                FramePtr frame(av_frame_alloc());
                group.error = frame ? avcodec_receive_frame(&context, frame.get()) : AVERROR(ENOMEM);
                if (group.error == 0) {
                    group.frames.push_back(std::move(frame));
                }
            }
            if (group.error != AVERROR(EAGAIN)) {
                break;
            }
            group.error = 0;
        }
        return group;
    }

    std::unique_ptr<Workers> workers_;
    std::vector<PacketPtr> packets_;         // The open group.
    std::deque<std::future<Group>> groups_;  // The groups in work, in order.
    std::deque<FramePtr> frames_;            // The frames of the last complete group.
    int error_{0};                           // The error after frames_.
    bool ended_{false};
    ThreadPool pool_;  // The last member, so that its threads stop first.
};

}  // namespace

/// Uses many threads for a codec that has only independent packets and no memory between them.
Result<std::unique_ptr<FrameDecoder>> FrameDecoder::create(const AVCodec& codec, const AVStream& stream,
                                                           usize threads) {
    auto context = open_context(codec, stream);
    if (!context) {
        return context.error();
    }
    if (threads <= 1 || codec.id != AV_CODEC_ID_FLAC) {
        return std::unique_ptr<FrameDecoder>(new SerialFrameDecoder(std::move(context).value()));
    }
    ParallelFrameDecoder::Workers::Options options;
    options.open = [&codec, &stream]() -> Result<std::unique_ptr<CodecPtr>> {
        auto worker = open_context(codec, stream);
        if (!worker) {
            return worker.error();
        }
        return std::make_unique<CodecPtr>(std::move(worker).value());
    };
    auto workers = ParallelFrameDecoder::Workers::create(std::move(options), threads);
    if (!workers) {
        return workers.error();
    }
    return std::unique_ptr<FrameDecoder>(
        new ParallelFrameDecoder(std::move(context).value(), std::move(workers).value()));
}

}  // namespace dc::media::detail

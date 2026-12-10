// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ndi/convert.hpp>
#include <deckcast/ndi/input.hpp>
#include <deckcast/ndi/output.hpp>
#include <utility>

namespace dc::ndi {

/// Makes the NDI source of a program output.
Result<ProgramOutput> ProgramOutput::make(Runtime& runtime, OutputOptions options) {
    if (options.frame_rate_n <= 0 || options.frame_rate_d <= 0) {
        return Error{ErrorCode::invalid_argument, "The NDI frame rate must be more than 0."};
    }
    SenderOptions sender_options;
    sender_options.name = options.name;
    sender_options.groups = options.groups;
    sender_options.clock_video = options.clock_video;
    sender_options.clock_audio = false;
    auto sender = runtime.make_sender(sender_options);
    if (!sender) {
        return sender.error();
    }
    return ProgramOutput(std::move(sender).value(), std::move(options));
}

/// Takes the sender and the settings.
ProgramOutput::ProgramOutput(std::unique_ptr<Sender> sender, OutputOptions options)
    : sender_(std::move(sender)), options_(std::move(options)) {}

/// Sends interleaved samples as planes.
void ProgramOutput::send_audio(std::span<const float> interleaved, int channels, int sample_rate,
                               std::int64_t timecode) {
    if (channels <= 0 || sample_rate <= 0 || interleaved.size() < static_cast<std::size_t>(channels)) {
        return;
    }
    deinterleave(interleaved, channels, planar_);
    AudioFrame frame;
    frame.sample_rate = sample_rate;
    frame.channels = channels;
    frame.samples = static_cast<int>(interleaved.size() / static_cast<std::size_t>(channels));
    frame.timecode = timecode;
    frame.planar = planar_.data();
    frame.channel_stride = frame.samples;
    sender_->send_audio(frame);
}

/// Sends a picture of 0xAARRGGBB pixels.
void ProgramOutput::send_picture(std::span<const std::uint32_t> argb, int width, int height, std::int64_t timecode) {
    VideoFrame frame = frame_from_argb(argb, width, height, scratch_);
    if (frame.data == nullptr) {
        return;
    }
    frame.format = options_.alpha ? PixelFormat::bgra : PixelFormat::bgrx;
    frame.frame_rate_n = options_.frame_rate_n;
    frame.frame_rate_d = options_.frame_rate_d;
    frame.timecode = timecode;
    sender_->send_video(frame);
}

/// Sends the now-playing metadata now and to later receivers.
void ProgramOutput::set_now_playing(const NowPlaying& track) {
    const std::string xml = now_playing_xml(track);
    sender_->set_connection_metadata(xml);
    sender_->send_metadata(xml);
}

/// Gives the number of connected receivers.
int ProgramOutput::connections() {
    return sender_->connections(0);
}

/// Gives the tally state.
Tally ProgramOutput::tally() {
    return sender_->tally(0);
}

/// Makes the receiver of an input.
Result<ProgramInput> ProgramInput::make(Runtime& runtime, InputOptions options) {
    ReceiverOptions receiver_options;
    receiver_options.source = std::move(options.source);
    receiver_options.name = std::move(options.name);
    receiver_options.bandwidth = options.bandwidth;
    receiver_options.color = ReceiveColor::bgra;
    auto receiver = runtime.make_receiver(receiver_options);
    if (!receiver) {
        return receiver.error();
    }
    return ProgramInput(std::move(receiver).value());
}

/// Takes the receiver.
ProgramInput::ProgramInput(std::unique_ptr<Receiver> receiver) : receiver_(std::move(receiver)) {}

/// Captures one item and converts it.
FrameKind ProgramInput::poll(std::uint32_t timeout_ms) {
    const Capture item = receiver_->capture(timeout_ms);
    switch (item.kind) {
        case FrameKind::video:
            if (to_argb(item.video, video_.argb)) {
                video_.width = item.video.width;
                video_.height = item.video.height;
                video_.frame_rate_n = item.video.frame_rate_n;
                video_.frame_rate_d = item.video.frame_rate_d;
                video_.timecode = item.video.timecode;
            } else {
                ++unconverted_;
                video_.width = 0;
                video_.height = 0;
            }
            break;
        case FrameKind::audio:
            interleave(item.audio, audio_.interleaved);
            audio_.sample_rate = item.audio.sample_rate;
            audio_.channels = item.audio.channels;
            audio_.timecode = item.audio.timecode;
            break;
        case FrameKind::metadata:
            metadata_.assign(item.metadata);
            if (auto track = parse_now_playing(metadata_)) {
                now_playing_ = std::move(track);
            }
            break;
        default: break;
    }
    receiver_->release();
    return item.kind;
}

/// Connects to another source.
void ProgramInput::connect(const Source& source) {
    receiver_->connect(source);
}

/// Sets the tally state.
void ProgramInput::set_tally(Tally tally) {
    receiver_->set_tally(tally);
}

/// Gives the number of connections.
int ProgramInput::connections() {
    return receiver_->connections();
}

}  // namespace dc::ndi

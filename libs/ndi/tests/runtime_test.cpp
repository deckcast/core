// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ndi/runtime.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "fake_ndi.hpp"
#include "runtime_impl.hpp"

using dc::f32;
using dc::u8;

namespace {

using namespace dc::ndi;

/// Gives a runtime over the fake functions, with a clean fake state.
std::shared_ptr<Runtime> fake_runtime() {
    fake::reset();
    return detail::make_runtime(fake::functions());
}

/// The runtime gives the version text of the library.
TEST(NdiRuntime, GivesTheVersion) {
    EXPECT_EQ(fake_runtime()->version(), "NDI SDK FAKE 6.0");
}

/// A sender needs a name, and passes its settings to NDI.
TEST(NdiRuntime, SenderPassesTheSettings) {
    auto runtime = fake_runtime();
    EXPECT_EQ(runtime->make_sender(SenderOptions{}).error().code, dc::ErrorCode::invalid_argument);
    SenderOptions options;
    options.name = "Program";
    options.groups = "studio";
    options.clock_video = true;
    options.clock_audio = false;
    {
        auto sender = runtime->make_sender(options);
        ASSERT_TRUE(sender.ok());
        EXPECT_EQ(fake::state().send_name, "Program");
        EXPECT_EQ(fake::state().send_groups, "studio");
        EXPECT_TRUE(fake::state().clock_video);
        EXPECT_FALSE(fake::state().clock_audio);
        EXPECT_EQ(fake::state().senders, 1);
    }
    EXPECT_EQ(fake::state().senders, 0);
}

/// A failed create gives an error.
TEST(NdiRuntime, CreateFailureGivesAnError) {
    auto runtime = fake_runtime();
    fake::state().create_fails = true;
    SenderOptions options;
    options.name = "X";
    EXPECT_EQ(runtime->make_sender(options).error().code, dc::ErrorCode::io);
    EXPECT_EQ(runtime->make_finder(FinderOptions{}).error().code, dc::ErrorCode::io);
    EXPECT_EQ(runtime->make_receiver(ReceiverOptions{}).error().code, dc::ErrorCode::io);
}

/// send_video gives the FourCC, the stride and the frame rate to NDI.
TEST(NdiRuntime, SendVideoConvertsTheFrame) {
    auto runtime = fake_runtime();
    SenderOptions options;
    options.name = "V";
    auto sender = std::move(runtime->make_sender(options)).value();
    const std::vector<u8> pixels(4 * 2 * 2, 7);
    VideoFrame frame;
    frame.width = 2;
    frame.height = 2;
    frame.format = PixelFormat::bgrx;
    frame.frame_rate_n = 60;
    frame.frame_rate_d = 1;
    frame.data = pixels.data();
    sender->send_video(frame);
    ASSERT_EQ(fake::state().videos.size(), 1u);
    const auto& sent = fake::state().videos[0];
    EXPECT_EQ(sent.fourcc, api::video_bgrx);
    EXPECT_EQ(sent.line_stride_in_bytes, 8);
    EXPECT_EQ(sent.frame_rate_n, 60);
    EXPECT_EQ(sent.frame_format_type, api::format_progressive);
    EXPECT_EQ(sent.timecode, synthesize_timecode);
    // A frame without pixels or with an unknown layout is not sent.
    frame.format = PixelFormat::other;
    sender->send_video(frame);
    sender->send_video(VideoFrame{});
    EXPECT_EQ(fake::state().videos.size(), 1u);
}

/// send_audio gives the stride in bytes.
TEST(NdiRuntime, SendAudioGivesTheStrideInBytes) {
    auto runtime = fake_runtime();
    SenderOptions options;
    options.name = "A";
    auto sender = std::move(runtime->make_sender(options)).value();
    const std::vector<f32> planes{1, 2, 3, 4, 5, 6};
    AudioFrame frame;
    frame.sample_rate = 44100;
    frame.channels = 2;
    frame.samples = 3;
    frame.planar = planes.data();
    sender->send_audio(frame);
    ASSERT_EQ(fake::state().audios.size(), 1u);
    EXPECT_EQ(fake::state().audios[0].channel_stride_in_bytes, 12);
    EXPECT_EQ(fake::state().audios[0].fourcc, api::audio_fltp);
    EXPECT_EQ(fake::state().audio_samples[0], planes);
}

/// Metadata lengths count the terminating null, and connection metadata replaces the old text.
TEST(NdiRuntime, MetadataLengthCountsTheNull) {
    auto runtime = fake_runtime();
    SenderOptions options;
    options.name = "M";
    auto sender = std::move(runtime->make_sender(options)).value();
    sender->send_metadata("<a/>");
    ASSERT_EQ(fake::state().metadata_sent.size(), 1u);
    EXPECT_EQ(fake::state().metadata_sent[0], "<a/>");
    EXPECT_EQ(fake::state().metadata_lengths[0], 5);
    sender->set_connection_metadata("<b/>");
    sender->set_connection_metadata("<c/>");
    EXPECT_EQ(fake::state().connection_metadata, (std::vector<std::string>{"<c/>"}));
    sender->set_connection_metadata("");
    EXPECT_TRUE(fake::state().connection_metadata.empty());
}

/// Connections and tally come from NDI.
TEST(NdiRuntime, ConnectionsAndTally) {
    auto runtime = fake_runtime();
    SenderOptions options;
    options.name = "T";
    auto sender = std::move(runtime->make_sender(options)).value();
    fake::state().connections = 3;
    fake::state().tally = api::TallyT{true, false};
    EXPECT_EQ(sender->connections(0), 3);
    const Tally tally = sender->tally(0);
    EXPECT_TRUE(tally.program);
    EXPECT_FALSE(tally.preview);
}

/// The finder copies the names and addresses.
TEST(NdiRuntime, FinderCopiesTheSources) {
    auto runtime = fake_runtime();
    auto finder = std::move(runtime->make_finder(FinderOptions{})).value();
    EXPECT_FALSE(finder->wait(0));
    fake::state().source_names = {"HOST (Cam 1)", "HOST (Deck A)"};
    fake::state().source_urls = {"10.0.0.2:5961", ""};
    EXPECT_TRUE(finder->wait(0));
    const auto sources = finder->sources();
    ASSERT_EQ(sources.size(), 2u);
    EXPECT_EQ(sources[0].name, "HOST (Cam 1)");
    EXPECT_EQ(sources[0].url, "10.0.0.2:5961");
    EXPECT_EQ(sources[1].url, "");
}

/// The receiver passes its settings and connects to other sources.
TEST(NdiRuntime, ReceiverPassesTheSettings) {
    auto runtime = fake_runtime();
    ReceiverOptions options;
    options.source.name = "HOST (Cam 1)";
    options.name = "Deck";
    options.bandwidth = Bandwidth::audio_only;
    options.color = ReceiveColor::rgba;
    auto receiver = std::move(runtime->make_receiver(options)).value();
    EXPECT_EQ(fake::state().recv_source, "HOST (Cam 1)");
    EXPECT_EQ(fake::state().recv_name, "Deck");
    EXPECT_EQ(fake::state().recv_create.bandwidth, api::bandwidth_audio_only);
    EXPECT_EQ(fake::state().recv_create.color_format, api::color_rgbx_rgba);
    receiver->connect(Source{"HOST (Cam 2)", ""});
    EXPECT_EQ(fake::state().recv_source, "HOST (Cam 2)");
    receiver->connect(Source{});
    EXPECT_EQ(fake::state().recv_source, "");
    receiver->set_tally(Tally{false, true});
    EXPECT_TRUE(fake::state().recv_tally.on_preview);
    receiver->send_metadata("<x/>");
    EXPECT_EQ(fake::state().recv_metadata, (std::vector<std::string>{"<x/>"}));
}

/// Capture gives each kind of item and frees each one exactly one time.
TEST(NdiRuntime, CaptureGivesAndFreesItems) {
    auto runtime = fake_runtime();
    std::vector<u8> pixels(16, 1);
    std::vector<f32> samples(8, 0.5f);
    fake::Item video;
    video.type = api::frame_video;
    video.video.xres = 2;
    video.video.yres = 2;
    video.video.fourcc = api::video_bgra;
    video.video.p_data = pixels.data();
    video.video.line_stride_in_bytes = 8;
    fake::Item audio;
    audio.type = api::frame_audio;
    audio.audio.no_channels = 2;
    audio.audio.no_samples = 4;
    audio.audio.sample_rate = 48000;
    audio.audio.p_data = reinterpret_cast<u8*>(samples.data());
    audio.audio.channel_stride_in_bytes = 16;
    fake::Item metadata;
    metadata.type = api::frame_metadata;
    metadata.metadata = "<m/>";
    {
        auto receiver = std::move(runtime->make_receiver(ReceiverOptions{})).value();
        fake::state().items = {video, audio, metadata};
        Capture item = receiver->capture(0);
        EXPECT_EQ(item.kind, FrameKind::video);
        EXPECT_EQ(item.video.format, PixelFormat::bgra);
        EXPECT_EQ(item.video.stride, 8);
        EXPECT_EQ(item.video.data, pixels.data());
        item = receiver->capture(0);
        EXPECT_EQ(fake::state().frees, 1);
        EXPECT_EQ(item.kind, FrameKind::audio);
        EXPECT_EQ(item.audio.channel_stride, 4);
        EXPECT_EQ(item.audio.planar, samples.data());
        receiver->release();
        receiver->release();
        EXPECT_EQ(fake::state().frees, 2);
        item = receiver->capture(0);
        EXPECT_EQ(item.kind, FrameKind::metadata);
        EXPECT_EQ(item.metadata, "<m/>");
        item = receiver->capture(0);
        EXPECT_EQ(item.kind, FrameKind::none);
        EXPECT_EQ(fake::state().frees, 3);
    }
    EXPECT_EQ(fake::state().frees, 3);
    EXPECT_EQ(fake::state().free_errors, 0);
    EXPECT_EQ(fake::state().receivers, 0);
}

/// The destructor frees an item that the caller did not release.
TEST(NdiRuntime, DestructorFreesTheLastItem) {
    auto runtime = fake_runtime();
    fake::Item metadata;
    metadata.type = api::frame_metadata;
    metadata.metadata = "<m/>";
    {
        auto receiver = std::move(runtime->make_receiver(ReceiverOptions{})).value();
        fake::state().items = {metadata};
        EXPECT_EQ(receiver->capture(0).kind, FrameKind::metadata);
    }
    EXPECT_EQ(fake::state().frees, 1);
}

/// A library that does not exist gives not_found.
TEST(NdiRuntime, MissingLibraryIsNotFound) {
    const auto runtime = load_runtime("/nonexistent/folder/libndi-missing.so");
    ASSERT_FALSE(runtime.ok());
    EXPECT_EQ(runtime.error().code, dc::ErrorCode::not_found);
}

/// The candidates end with the plain library name, so the system search path is tried.
TEST(NdiRuntime, CandidatesIncludeThePlainName) {
    const auto candidates = runtime_candidates();
    ASSERT_FALSE(candidates.empty());
    bool plain = false;
    for (const auto& path : candidates) {
        plain = plain || !path.has_parent_path();
    }
    EXPECT_TRUE(plain);
}

}  // namespace

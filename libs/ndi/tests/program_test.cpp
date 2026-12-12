// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/ndi/input.hpp>
#include <deckcast/ndi/output.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "fake_ndi.hpp"
#include "runtime_impl.hpp"

using dc::f32;
using dc::u32;
using dc::u8;

namespace {

using namespace dc::ndi;

/// Gives a runtime over the fake functions, with a clean fake state.
std::shared_ptr<Runtime> fake_runtime() {
    fake::reset();
    return detail::make_runtime(fake::functions());
}

/// The output clocks video and never audio.
TEST(NdiProgram, OutputClocksVideoOnly) {
    auto runtime = fake_runtime();
    OutputOptions options;
    options.name = "Main";
    auto output = ProgramOutput::make(*runtime, options);
    ASSERT_TRUE(output.ok());
    EXPECT_EQ(fake::state().send_name, "Main");
    EXPECT_TRUE(fake::state().clock_video);
    EXPECT_FALSE(fake::state().clock_audio);
    options.frame_rate_d = 0;
    EXPECT_EQ(ProgramOutput::make(*runtime, options).error().code, dc::ErrorCode::invalid_argument);
}

/// send_audio sends interleaved samples as planes.
TEST(NdiProgram, OutputSendsPlanarAudio) {
    auto runtime = fake_runtime();
    auto output = std::move(ProgramOutput::make(*runtime, OutputOptions{})).value();
    const std::vector<f32> stereo{1, -1, 2, -2, 3, -3};
    output.send_audio(stereo, 2, 48000);
    ASSERT_EQ(fake::state().audios.size(), 1u);
    EXPECT_EQ(fake::state().audios[0].no_samples, 3);
    EXPECT_EQ(fake::state().audios[0].sample_rate, 48000);
    EXPECT_EQ(fake::state().audio_samples[0], (std::vector<f32>{1, 2, 3, -1, -2, -3}));
    // Bad blocks are not sent.
    output.send_audio(stereo, 0, 48000);
    output.send_audio(std::vector<f32>{1}, 2, 48000);
    EXPECT_EQ(fake::state().audios.size(), 1u);
}

/// send_picture sends BGRA, or BGRX without alpha, at the frame rate of the output.
TEST(NdiProgram, OutputSendsPictures) {
    auto runtime = fake_runtime();
    OutputOptions options;
    options.frame_rate_n = 25;
    auto output = std::move(ProgramOutput::make(*runtime, options)).value();
    const std::vector<u32> argb{0x80FF0000u, 0xFF00FF00u};
    output.send_picture(argb, 2, 1);
    ASSERT_EQ(fake::state().videos.size(), 1u);
    EXPECT_EQ(fake::state().videos[0].fourcc, api::video_bgra);
    EXPECT_EQ(fake::state().videos[0].frame_rate_n, 25);
    EXPECT_EQ(fake::state().video_bytes[0], (std::vector<u8>{0, 0, 0xFF, 0x80, 0, 0xFF, 0, 0xFF}));
    output.send_picture(argb, 2, 2);
    EXPECT_EQ(fake::state().videos.size(), 1u);

    options.alpha = false;
    auto opaque = std::move(ProgramOutput::make(*runtime, options)).value();
    opaque.send_picture(argb, 2, 1);
    ASSERT_EQ(fake::state().videos.size(), 2u);
    EXPECT_EQ(fake::state().videos[1].fourcc, api::video_bgrx);
}

/// set_now_playing sends the track now and keeps it for later receivers.
TEST(NdiProgram, OutputSendsNowPlaying) {
    auto runtime = fake_runtime();
    auto output = std::move(ProgramOutput::make(*runtime, OutputOptions{})).value();
    NowPlaying track;
    track.title = "Song";
    track.artist = "Band";
    output.set_now_playing(track);
    const std::string xml = now_playing_xml(track);
    EXPECT_EQ(fake::state().metadata_sent, (std::vector<std::string>{xml}));
    EXPECT_EQ(fake::state().connection_metadata, (std::vector<std::string>{xml}));
    fake::state().connections = 2;
    EXPECT_EQ(output.connections(), 2);
}

/// The input converts video, audio and metadata, and reads now playing.
TEST(NdiProgram, InputConvertsItems) {
    auto runtime = fake_runtime();
    InputOptions options;
    options.source.name = "HOST (DeckCast)";
    auto input = std::move(ProgramInput::make(*runtime, options)).value();
    EXPECT_EQ(fake::state().recv_create.color_format, api::color_bgrx_bgra);
    EXPECT_EQ(fake::state().recv_source, "HOST (DeckCast)");

    std::vector<u8> pixels{0x11, 0x22, 0x33, 0x44};
    std::vector<f32> planes{1, 2, 10, 20};
    fake::Item video;
    video.type = api::frame_video;
    video.video.xres = 1;
    video.video.yres = 1;
    video.video.fourcc = api::video_bgra;
    video.video.frame_rate_n = 50;
    video.video.frame_rate_d = 1;
    video.video.p_data = pixels.data();
    video.video.line_stride_in_bytes = 4;
    fake::Item audio;
    audio.type = api::frame_audio;
    audio.audio.sample_rate = 44100;
    audio.audio.no_channels = 2;
    audio.audio.no_samples = 2;
    audio.audio.p_data = reinterpret_cast<u8*>(planes.data());
    audio.audio.channel_stride_in_bytes = 8;
    fake::Item metadata;
    metadata.type = api::frame_metadata;
    metadata.metadata = "<deckcast_now_playing title=\"T\" artist=\"A\"/>";
    fake::state().items = {video, audio, metadata};

    EXPECT_EQ(input.poll(0), FrameKind::video);
    EXPECT_EQ(input.video().width, 1);
    EXPECT_EQ(input.video().frame_rate_n, 50);
    EXPECT_EQ(input.video().argb, (std::vector<u32>{0x44332211u}));
    EXPECT_EQ(input.poll(0), FrameKind::audio);
    EXPECT_EQ(input.audio().sample_rate, 44100);
    EXPECT_EQ(input.audio().interleaved, (std::vector<f32>{1, 10, 2, 20}));
    EXPECT_EQ(input.poll(0), FrameKind::metadata);
    ASSERT_TRUE(input.now_playing().has_value());
    EXPECT_EQ(input.now_playing()->title, "T");
    EXPECT_EQ(input.poll(0), FrameKind::none);
    EXPECT_EQ(fake::state().frees, 3);
    EXPECT_EQ(fake::state().free_errors, 0);
}

/// A video frame in a layout that the input cannot convert is counted.
TEST(NdiProgram, InputCountsUnconvertedFrames) {
    auto runtime = fake_runtime();
    auto input = std::move(ProgramInput::make(*runtime, InputOptions{})).value();
    std::vector<u8> pixels(16);
    fake::Item video;
    video.type = api::frame_video;
    video.video.xres = 2;
    video.video.yres = 2;
    video.video.fourcc = static_cast<api::VideoFourCC>(api::fourcc('P', '2', '1', '6'));
    video.video.p_data = pixels.data();
    fake::state().items = {video};
    EXPECT_EQ(input.poll(0), FrameKind::video);
    EXPECT_EQ(input.unconverted_frames(), 1u);
    EXPECT_EQ(input.video().width, 0);
}

/// The input passes connect and tally to the receiver.
TEST(NdiProgram, InputConnectsAndSetsTally) {
    auto runtime = fake_runtime();
    auto input = std::move(ProgramInput::make(*runtime, InputOptions{})).value();
    input.connect(Source{"HOST (B)", ""});
    EXPECT_EQ(fake::state().recv_source, "HOST (B)");
    input.set_tally(Tally{true, false});
    EXPECT_TRUE(fake::state().recv_tally.on_program);
}

}  // namespace

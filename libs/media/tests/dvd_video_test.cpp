// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/media/decoder.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <fstream>
#include <numbers>
#include <vector>

#include "media_test_util.hpp"

namespace dc::media {
namespace {

/// Makes a test picture: a gradient with a bar that moves with the frame number.
RgbFrame make_picture(u32 width, u32 height, u32 frame) {
    RgbFrame f;
    f.width = width;
    f.height = height;
    f.pixels.resize(static_cast<usize>(width) * height * 3);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* p = &f.pixels[(static_cast<usize>(y) * width + x) * 3];
            const bool bar = (x + frame * 8) % width < 40;
            p[0] = bar ? 255 : static_cast<u8>(x * 255 / width);
            p[1] = bar ? 255 : static_cast<u8>(y * 255 / height);
            p[2] = 96;
        }
    }
    return f;
}

/// Writes a 24-bit BMP file of one colour.
void write_bmp(const std::filesystem::path& file, u32 width, u32 height, u8 r, u8 g, u8 b) {
    const u32 row = (width * 3 + 3) & ~3U;
    const u32 size = 54 + row * height;
    std::vector<u8> bytes(size, 0);
    /// Stores a little-endian value of n bytes.
    auto put = [&bytes](usize at, u32 value, int n) {
        for (int i = 0; i < n; ++i) {
            bytes[at + static_cast<usize>(i)] = static_cast<u8>(value >> (8 * i));
        }
    };
    bytes[0] = 'B';
    bytes[1] = 'M';
    put(2, size, 4);
    put(10, 54, 4);
    put(14, 40, 4);
    put(18, width, 4);
    put(22, height, 4);
    put(26, 1, 2);
    put(28, 24, 2);
    put(34, row * height, 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* p = &bytes[54 + static_cast<usize>(y) * row + x * 3];
            p[0] = b;
            p[1] = g;
            p[2] = r;
        }
    }
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes a stream of a number of frames of the test picture with a 440 Hz tone.
void write_test_stream(const std::filesystem::path& file, const DvdVideoFormat& format, u32 frames) {
    auto writer = DvdStreamWriter::create(file, format);
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    const auto per_frame =
        static_cast<usize>(disc_audio_rate(format.disc) * dvd_frame_ticks(format.system) / kDvdTicksPerSecond);
    std::vector<f32> tone(per_frame * 2);
    usize n = 0;
    for (u32 i = 0; i < frames; ++i) {
        ASSERT_TRUE(writer.value()->write_frame(make_picture(320, 240, i)).ok());
        for (usize s = 0; s < per_frame; ++s, ++n) {
            const f32 v = 0.4f * static_cast<f32>(std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<f64>(n) /
                                                           disc_audio_rate(format.disc)));
            tone[s * 2] = v;
            tone[s * 2 + 1] = v;
        }
        ASSERT_TRUE(writer.value()->write_audio(tone).ok());
    }
    ASSERT_TRUE(writer.value()->finish().ok());
    EXPECT_EQ(writer.value()->frames(), frames);
}

/// Gives the size of a file.
u64 size_of(const std::filesystem::path& file) {
    return static_cast<u64>(std::filesystem::file_size(file));
}

/// Fits wide pictures with bars above and below, narrow pictures with bars at the sides, and keeps the sizes even.
TEST(DvdVideo, FitsPicturesIntoTheFrame) {
    EXPECT_EQ(fit_picture(640, 480, TvSystem::ntsc, false), (FrameArea{0, 0, 720, 480}));
    EXPECT_EQ(fit_picture(1920, 1080, TvSystem::ntsc, true), (FrameArea{0, 0, 720, 480}));
    EXPECT_EQ(fit_picture(1920, 1080, TvSystem::ntsc, false), (FrameArea{0, 60, 720, 360}));
    EXPECT_EQ(fit_picture(640, 480, TvSystem::pal, true), (FrameArea{90, 0, 540, 576}));
    const FrameArea tall = fit_picture(1080, 1920, TvSystem::pal, false);
    EXPECT_EQ(tall.height, 576U);
    EXPECT_EQ(tall.width % 2, 0U);
    EXPECT_EQ(tall.x + tall.width / 2, 360U);
    EXPECT_EQ(fit_picture(0, 10, TvSystem::pal, false), (FrameArea{}));
}

/// Writes an NTSC stream in 2048-byte packs that FFmpeg reads back as MPEG-2 video and AC-3 audio.
TEST(DvdVideo, WritesADvdProgramStream) {
    test::TempFile file("ntsc.mpg");
    DvdVideoFormat format;
    write_test_stream(file.path(), format, 60);
    EXPECT_EQ(size_of(file.path()) % 2048, 0U);
    std::ifstream in(file.path(), std::ios::binary);
    char head[4] = {};
    in.read(head, 4);
    EXPECT_EQ(std::vector<u8>(head, head + 4), (std::vector<u8>{0x00, 0x00, 0x01, 0xBA}));

    auto info = probe_video(file.path());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().codec, "mpeg2video");
    EXPECT_EQ(info.value().width, 720U);
    EXPECT_EQ(info.value().height, 480U);
    EXPECT_NEAR(info.value().frame_rate, 29.97, 0.01);
    EXPECT_NEAR(info.value().display_aspect, 4.0 / 3.0, 0.01);
    EXPECT_EQ(info.value().audio_codec, "ac3");
    EXPECT_EQ(info.value().audio_rate, 48000U);
    EXPECT_EQ(info.value().audio_channels, 2);

    auto audio = decode_file(file.path(), DecoderOptions{48000, 2});
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_NEAR(static_cast<f64>(audio.value().frames()) / 48000.0, 60.0 * 1001.0 / 30000.0, 0.05);
    EXPECT_GT(test::channel_rms(audio.value(), 0, 9600, 48000), 0.2);
}

/// Writes the streams of a Video CD and of a Super Video CD: the codecs, the sizes, the rates and the packs.
TEST(DvdVideo, WritesVideoCdStreams) {
    for (const VideoDisc disc : {VideoDisc::video_cd, VideoDisc::super_video_cd}) {
        for (const TvSystem system : {TvSystem::ntsc, TvSystem::pal}) {
            const bool vcd = disc == VideoDisc::video_cd;
            test::TempFile file("vcd.mpg");
            const DvdVideoFormat format = disc_video_format(disc, system);
            write_test_stream(file.path(), format, 60);
            EXPECT_EQ(size_of(file.path()) % 2324, 0U);
            auto info = probe_video(file.path());
            ASSERT_TRUE(info.ok()) << info.error().message;
            EXPECT_EQ(info.value().codec, vcd ? "mpeg1video" : "mpeg2video");
            EXPECT_EQ((FrameSize{info.value().width, info.value().height}), disc_frame_size(format));
            EXPECT_EQ(info.value().width, vcd ? 352U : 480U);
            EXPECT_NEAR(info.value().display_aspect, 4.0 / 3.0, 0.05);
            EXPECT_EQ(info.value().audio_codec, "mp2");
            EXPECT_EQ(info.value().audio_rate, 44100U);
            auto audio = decode_file(file.path(), DecoderOptions{44100, 2});
            ASSERT_TRUE(audio.ok()) << audio.error().message;
            EXPECT_GT(test::channel_rms(audio.value(), 0, 9600, 44100), 0.2);
        }
    }
    test::TempFile file("vcd-bad.mpg");
    DvdVideoFormat fast = disc_video_format(VideoDisc::video_cd, TvSystem::ntsc);
    fast.video_kbps = 2000;
    EXPECT_FALSE(DvdStreamWriter::create(file.path(), fast).ok());
    // A Video CD has no 16:9 shape: the picture gets black bars.
    fast.widescreen = true;
    EXPECT_EQ(fit_picture(1920, 1080, fast), (FrameArea{0, 30, 352, 180}));
}

/// Encodes a still: one I-picture between a sequence header and the end code, inside the size limit.
TEST(DvdVideo, EncodesStills) {
    const RgbFrame picture = make_picture(640, 480, 3);
    for (const VideoDisc disc : {VideoDisc::video_cd, VideoDisc::super_video_cd}) {
        const DvdVideoFormat format = disc_video_format(disc, TvSystem::pal);
        auto still = encode_disc_still(picture, {704, 576}, format, 100000);
        ASSERT_TRUE(still.ok()) << still.error().message;
        const auto& bytes = still.value();
        EXPECT_LE(bytes.size(), 100000U);
        EXPECT_EQ(std::vector<u8>(bytes.begin(), bytes.begin() + 6), (std::vector<u8>{0, 0, 1, 0xB3, 0x2C, 0x02}));
        EXPECT_EQ(std::vector<u8>(bytes.end() - 4, bytes.end()), (std::vector<u8>{0, 0, 1, 0xB7}));
        // A smaller limit gives a lower quality, and an impossible limit gives an error.
        auto small = encode_disc_still(picture, {704, 576}, format, bytes.size() / 2);
        ASSERT_TRUE(small.ok()) << small.error().message;
        EXPECT_LE(small.value().size(), bytes.size() / 2);
        EXPECT_FALSE(encode_disc_still(picture, {704, 576}, format, 100).ok());
        EXPECT_FALSE(encode_disc_still({}, {704, 576}, format, 100000).ok());
    }
}

/// Makes a PAL 16:9 slideshow with a crossfade and silence, and gives the start of each picture.
TEST(DvdVideo, EncodesASlideshow) {
    test::TempFile red("red.bmp");
    test::TempFile blue("blue.bmp");
    test::TempFile file("slides.mpg");
    write_bmp(red.path(), 64, 48, 255, 0, 0);
    write_bmp(blue.path(), 48, 64, 0, 0, 255);
    auto picture = read_picture(red.path());
    ASSERT_TRUE(picture.ok()) << picture.error().message;
    EXPECT_EQ(picture.value().width, 64U);
    EXPECT_EQ(picture.value().pixels[0], 255);
    EXPECT_EQ(picture.value().pixels[2], 0);

    DvdTitleSource source;
    source.clips.push_back({DvdClip::Kind::picture, red.path(), 0, 0, kDvdTicksPerSecond});
    source.clips.push_back({DvdClip::Kind::picture, blue.path(), 0, 0, 0});
    source.slide_time = kDvdTicksPerSecond / 2;
    source.crossfade = kDvdTicksPerSecond / 5;
    DvdVideoFormat format;
    format.system = TvSystem::pal;
    format.widescreen = true;
    s64 last_done = -1;
    auto report =
        encode_dvd_title(source, file.path(), format, [&last_done](s64 done, s64 /*total*/) { last_done = done; });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().frames, 25 + 13);
    EXPECT_EQ(report.value().clip_starts, (std::vector<s64>{0, 25 * 3600}));
    EXPECT_EQ(last_done, report.value().duration);
    auto info = probe_video(file.path());
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().height, 576U);
    EXPECT_NEAR(info.value().frame_rate, 25.0, 0.01);
    EXPECT_NEAR(info.value().display_aspect, 16.0 / 9.0, 0.01);
}

/// Encodes a part of a video file into PAL: the in time moves the start, the frame rate changes, and the sound
/// comes along.
TEST(DvdVideo, EncodesAPartOfAVideo) {
    test::TempFile input("input.mpg");
    test::TempFile file("part.mpg");
    write_test_stream(input.path(), DvdVideoFormat{}, 90);  // 3.003 s of NTSC.
    DvdTitleSource source;
    source.clips.push_back({DvdClip::Kind::video, input.path(), kDvdTicksPerSecond, 2 * kDvdTicksPerSecond, 0});
    DvdVideoFormat format;
    format.system = TvSystem::pal;
    auto report = encode_dvd_title(source, file.path(), format);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_NEAR(static_cast<f64>(report.value().frames), 25.0, 1.0);
    auto audio = decode_file(file.path(), DecoderOptions{48000, 2});
    ASSERT_TRUE(audio.ok());
    EXPECT_GT(test::channel_rms(audio.value(), 0, 4800, 38400), 0.2);

    DvdTitleSource whole;
    whole.clips.push_back({DvdClip::Kind::video, input.path(), 0, 0, 0});
    auto all = encode_dvd_title(whole, file.path(), DvdVideoFormat{});
    ASSERT_TRUE(all.ok()) << all.error().message;
    EXPECT_NEAR(static_cast<f64>(all.value().frames), 90.0, 2.0);
}

/// Takes the alpha and the colour of an overlay from a paint on black and a paint on white.
TEST(DvdVideo, MakesOverlaysFromMattes) {
    RgbFrame black{3, 1, {200, 10, 10, 0, 0, 0, 64, 64, 64}};
    RgbFrame white{3, 1, {200, 10, 10, 255, 255, 255, 191, 191, 191}};
    auto overlay = overlay_from_mattes(black, white);
    ASSERT_TRUE(overlay.ok()) << overlay.error().message;
    EXPECT_EQ(overlay.value().pixels, (std::vector<u8>{200, 10, 10, 255, 0, 0, 0, 0, 128, 128, 128, 128}));
    EXPECT_FALSE(overlay_from_mattes(black, RgbFrame{1, 1, {0, 0, 0}}).ok());
}

/// Lays an overlay of another size over a frame: covered, see-through and half see-through pixels.
TEST(DvdVideo, LaysOverlaysOverFrames) {
    RgbFrame frame{4, 2, std::vector<u8>(4 * 2 * 3, 100)};
    RgbaFrame overlay{2, 1, {255, 0, 0, 255, 0, 0, 255, 128}};
    lay_over(frame, overlay);
    EXPECT_EQ(frame.pixels[0], 255);  // Covered by red.
    EXPECT_EQ(frame.pixels[1], 0);
    const usize right = 3 * 3;  // The last pixel of the first row: half blue.
    EXPECT_EQ(frame.pixels[right], 50);
    EXPECT_EQ(frame.pixels[right + 2], 178);
    EXPECT_EQ(frame.pixels[(4 + 1) * 3], 255);  // The second row uses the same overlay row.
}

/// Encodes a still menu with silence, and a moving menu whose video starts again, with the overlay and the music.
TEST(DvdVideo, EncodesStillAndMovingMenus) {
    test::TempFile input("menu-input.mpg");
    test::TempFile file("menu.mpg");
    write_test_stream(input.path(), DvdVideoFormat{}, 30);  // About 1 s of NTSC with a tone.

    DvdMenuSource still;
    still.still = make_picture(320, 240, 0);
    still.length = kDvdTicksPerSecond / 2;
    auto a = encode_dvd_menu(still, file.path(), DvdVideoFormat{});
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value().frames, 15);

    DvdMenuSource moving;
    moving.video = input.path();
    moving.music = input.path();
    moving.length = 5 * kDvdTicksPerSecond / 2;
    moving.overlay = RgbaFrame{2, 2, {255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}};
    auto b = encode_dvd_menu(moving, file.path(), DvdVideoFormat{});
    ASSERT_TRUE(b.ok()) << b.error().message;
    EXPECT_NEAR(static_cast<f64>(b.value().frames), 75.0, 1.0);
    auto first = read_picture(file.path());
    ASSERT_TRUE(first.ok()) << first.error().message;
    EXPECT_GT(first.value().pixels[0], 230);  // The white quarter of the overlay.
    auto audio = decode_file(file.path(), DecoderOptions{48000, 2});
    ASSERT_TRUE(audio.ok());
    EXPECT_GT(test::channel_rms(audio.value(), 0, 4800, 38400), 0.2);    // The music.
    EXPECT_LT(test::channel_rms(audio.value(), 0, 72000, 96000), 0.02);  // Silence after the music.

    // A still menu with a video button in the top left quarter: the video goes into its part, the rest stays black.
    DvdMenuSource button;
    button.still = RgbFrame{64, 48, std::vector<u8>(64 * 48 * 3, 0)};
    button.videos.push_back({input.path(), kDvdTicksPerSecond / 2, 0.0, 0.0, 0.5, 0.5});
    button.length = 2 * kDvdTicksPerSecond;
    auto c = encode_dvd_menu(button, file.path(), DvdVideoFormat{});
    ASSERT_TRUE(c.ok()) << c.error().message;
    EXPECT_EQ(c.value().frames, 60);
    auto with_button = read_picture(file.path());
    ASSERT_TRUE(with_button.ok());
    const auto& bp = with_button.value();
    EXPECT_GT(bp.pixels[(120 * bp.width + 180) * 3 + 2], 60);  // The blue of the test picture in the part.
    EXPECT_LT(bp.pixels[(360 * bp.width + 540) * 3 + 2], 30);  // Black outside it.

    EXPECT_FALSE(encode_dvd_menu({}, file.path(), DvdVideoFormat{}).ok());
    DvdMenuSource missing;
    missing.video = test::temp_file("missing-menu.mpg");
    EXPECT_FALSE(encode_dvd_menu(missing, file.path(), DvdVideoFormat{}).ok());
    std::atomic<bool> cancel{true};
    auto stopped = encode_dvd_menu(still, file.path(), DvdVideoFormat{}, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

/// Reads the frames of a video for the editor: 12 frames in a second, cut to cover the size, and at most the limit.
TEST(DvdVideo, ReadsVideoFramesForTheEditor) {
    test::TempFile input("frames-input.mpg");
    write_test_stream(input.path(), DvdVideoFormat{}, 60);  // About 2 s of NTSC.
    auto frames = read_video_frames(input.path());
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    EXPECT_NEAR(static_cast<f64>(frames.value().size()), 24.0, 2.0);
    EXPECT_EQ(frames.value().front().width, 320U);
    EXPECT_EQ(frames.value().front().height, 240U);
    EXPECT_NE(frames.value().front().pixels, frames.value()[12].pixels);  // The bar moves.

    VideoFrameRequest later{12.0, 320, 240, 720, kDvdTicksPerSecond};
    auto second = read_video_frames(input.path(), later);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_NEAR(static_cast<f64>(second.value().size()), 12.0, 2.0);
    /// Gives the mean difference of the bytes of two frames of the same size.
    auto difference = [](const RgbFrame& a, const RgbFrame& b) {
        f64 sum = 0.0;
        for (usize i = 0; i < a.pixels.size(); ++i) {
            sum += std::abs(static_cast<f64>(a.pixels[i]) - static_cast<f64>(b.pixels[i]));
        }
        return sum / static_cast<f64>(a.pixels.size());
    };
    // It starts 1 s in: its first frame is close to frame 12 of the whole read, not to frame 0.
    EXPECT_LT(difference(second.value().front(), frames.value()[12]),
              difference(second.value().front(), frames.value()[0]) / 4.0);

    VideoFrameRequest small{6.0, 64, 64, 5, 0};
    auto few = read_video_frames(input.path(), small);
    ASSERT_TRUE(few.ok()) << few.error().message;
    EXPECT_EQ(few.value().size(), 5U);
    EXPECT_EQ(few.value().front().width, 64U);

    EXPECT_FALSE(read_video_frames(test::temp_file("missing-frames.mpg")).ok());
    EXPECT_FALSE(read_video_frames(input.path(), VideoFrameRequest{0.0, 320, 240, 10}).ok());
    std::atomic<bool> cancel{true};
    auto stopped = read_video_frames(input.path(), {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

/// Refuses bad rates, empty titles and missing files, and stops when asked.
TEST(DvdVideo, RefusesBadInputAndStops) {
    test::TempFile file("bad.mpg");
    DvdVideoFormat fast;
    fast.video_kbps = 9500;
    EXPECT_FALSE(DvdStreamWriter::create(file.path(), fast).ok());
    EXPECT_FALSE(encode_dvd_title({}, file.path(), DvdVideoFormat{}).ok());
    DvdTitleSource missing;
    missing.clips.push_back({DvdClip::Kind::picture, test::temp_file("missing.png"), 0, 0, 0});
    EXPECT_FALSE(encode_dvd_title(missing, file.path(), DvdVideoFormat{}).ok());
    EXPECT_FALSE(probe_video(test::temp_file("missing.mpg")).ok());

    test::TempFile red("stop.bmp");
    write_bmp(red.path(), 16, 16, 200, 10, 10);
    DvdTitleSource slides;
    slides.clips.push_back({DvdClip::Kind::picture, red.path(), 0, 0, 0});
    std::atomic<bool> cancel{true};
    auto stopped = encode_dvd_title(slides, file.path(), DvdVideoFormat{}, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::media

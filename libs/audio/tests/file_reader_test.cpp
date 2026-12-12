// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/file_reader.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <vector>

using dc::f32;
using dc::s32;
using dc::usize;

namespace {

/// Makes 16-bit stereo audio where frame f has the value f / 32768 on the left channel.
dc::formats::PcmAudio make_audio(usize frames) {
    dc::formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    for (usize f = 0; f < frames; ++f) {
        audio.samples.push_back(dc::formats::int_to_float(static_cast<s32>(f % 30000), 16));
        audio.samples.push_back(-0.5F);
    }
    return audio;
}

/// Checks that a WAV file plays through open_file_reader() and the Player with the same samples.
TEST(FileReader, PlaysWavFile) {
    const auto path = std::filesystem::temp_directory_path() / "dc_audio_test_file_reader.wav";
    const auto audio = make_audio(10000);
    ASSERT_TRUE(dc::formats::write_wav(path, audio, dc::formats::SampleFormat::int16).ok());

    auto reader = dc::audio::open_file_reader(path);
    ASSERT_TRUE(reader.ok()) << reader.error().message;
    EXPECT_EQ(reader.value()->sample_rate(), 44100U);
    EXPECT_EQ(reader.value()->channels(), 2U);
    EXPECT_EQ(reader.value()->length(), 10000);

    dc::audio::Player player(dc::audio::PlayerConfig{44100, 2, 4096});
    ASSERT_TRUE(player.load(std::move(reader).value()).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();
    std::vector<f32> out(1000 * 2);
    player.render(out, 2);
    for (usize i = 0; i < out.size(); ++i) {
        ASSERT_EQ(out[i], audio.samples[i]) << "sample " << i;
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

/// Checks that a file that does not exist gives an error.
TEST(FileReader, MissingFileFails) {
    auto reader = dc::audio::open_file_reader("/does/not/exist.flac");
    EXPECT_FALSE(reader.ok());
}

}  // namespace

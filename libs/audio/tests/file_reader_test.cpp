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

/// Checks the case of a DJ: a track from a removable drive is loaded on a deck in memory, the drive is
/// removed (here the file is deleted) before play, and the deck then plays and seeks the whole track.
TEST(FileReader, InMemoryPlaysAfterFileIsRemoved) {
    const auto path = std::filesystem::temp_directory_path() / "dc_audio_test_removed_drive.wav";
    const auto audio = make_audio(20000);
    ASSERT_TRUE(dc::formats::write_wav(path, audio, dc::formats::SampleFormat::int16).ok());

    auto reader = dc::audio::open_file_reader_in_memory(path);
    ASSERT_TRUE(reader.ok()) << reader.error().message;
    std::error_code ec;
    ASSERT_TRUE(std::filesystem::remove(path, ec));  // The drive is removed.

    dc::audio::Player player(dc::audio::PlayerConfig{44100, 2, 4096});
    ASSERT_TRUE(player.load(std::move(reader).value()).ok());
    player.seek(15000);  // Past the read-ahead buffer, so the reader must decode after the removal.
    std::vector<f32> out(1000 * 2);
    player.render(out, 2);  // Removes the old blocks from the buffer.
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();
    player.render(out, 2);
    for (usize i = 0; i < out.size(); ++i) {
        ASSERT_EQ(out[i], audio.samples[15000 * 2 + i]) << "sample " << i;
    }
    EXPECT_FALSE(player.last_error().has_value());
    EXPECT_EQ(player.underruns(), 0U);
}

/// Checks that a missing file gives not_found in memory mode, before a deck takes the reader.
TEST(FileReader, InMemoryMissingFileFails) {
    auto reader = dc::audio::open_file_reader_in_memory("/does/not/exist.flac");
    ASSERT_FALSE(reader.ok());
    EXPECT_EQ(reader.error().code, dc::ErrorCode::not_found);
}

}  // namespace

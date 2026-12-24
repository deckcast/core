// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>

#include <vector>

#include <deckcast/disc_jobs/wav_writer.hpp>
#include "test_files.hpp"

namespace dc::disc_jobs {
namespace {

/// Checks the header and the audio of a written file, and that core reads it back.
TEST(WavWriter, WritesAFileThatCoreReads) {
    test::TestDir dir;
    const auto file = dir.path() / "a" / "b.wav";
    std::vector<u8> audio(2352 * 3);
    for (usize i = 0; i < audio.size(); ++i) {
        audio[i] = static_cast<u8>(i * 7);
    }
    {
        auto writer = WavWriter::create(file);
        ASSERT_TRUE(writer.ok()) << writer.error().message;
        ASSERT_TRUE(writer.value().write(std::span(audio).first(1000)).ok());
        ASSERT_TRUE(writer.value().write(std::span(audio).subspan(1000)).ok());
        EXPECT_EQ(writer.value().bytes(), audio.size());
        EXPECT_FALSE(std::filesystem::exists(file));
        ASSERT_TRUE(writer.value().finish().ok());
    }
    const auto bytes = test::read_file(file);
    ASSERT_EQ(bytes.size(), 44 + audio.size());
    const auto header = cd_wav_header(static_cast<u32>(audio.size()));
    EXPECT_TRUE(std::equal(header.begin(), header.end(), bytes.begin()));
    EXPECT_TRUE(std::equal(audio.begin(), audio.end(), bytes.begin() + 44));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "a" / "b.wav.part"));

    auto pcm = formats::read_wav(file);
    ASSERT_TRUE(pcm.ok()) << pcm.error().message;
    EXPECT_EQ(pcm.value().sample_rate, 44100U);
    EXPECT_EQ(pcm.value().channels, 2U);
    EXPECT_EQ(pcm.value().frames(), audio.size() / 4);
}

/// Checks that a writer that is not finished leaves no file.
TEST(WavWriter, AbandonedFileIsRemoved) {
    test::TestDir dir;
    const auto file = dir.path() / "x.wav";
    {
        auto writer = WavWriter::create(file);
        ASSERT_TRUE(writer.ok());
        const std::vector<u8> audio(400, 1);
        ASSERT_TRUE(writer.value().write(audio).ok());
    }
    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "x.wav.part"));
}

/// Checks that a part of a sample frame cannot be finished.
TEST(WavWriter, PartFrameFails) {
    test::TestDir dir;
    auto writer = WavWriter::create(dir.path() / "y.wav");
    ASSERT_TRUE(writer.ok());
    const std::vector<u8> audio(6, 0);
    ASSERT_TRUE(writer.value().write(audio).ok());
    EXPECT_EQ(writer.value().finish().error().code, ErrorCode::invalid_argument);
}

/// Checks an empty file: a header with a data size of 0.
TEST(WavWriter, EmptyFile) {
    test::TestDir dir;
    const auto file = dir.path() / "e.wav";
    auto writer = WavWriter::create(file);
    ASSERT_TRUE(writer.ok());
    ASSERT_TRUE(writer.value().finish().ok());
    EXPECT_EQ(test::read_file(file).size(), 44U);
}

}  // namespace
}  // namespace dc::disc_jobs

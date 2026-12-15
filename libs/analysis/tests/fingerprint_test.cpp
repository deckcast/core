// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/fingerprint.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <system_error>
#include <vector>

#ifdef DC_ANALYSIS_HAS_MEDIA
#include <deckcast/media/encoder.hpp>
#endif

using dc::f32;
using dc::f64;
using dc::u32;
using dc::usize;
using dc::analysis::AudioFingerprint;

namespace {

/// Makes a melody: a chord of two notes each 0.4 s, from a seed, with a little noise. A different seed
/// is a different song for the fingerprint.
dc::formats::PcmAudio melody(u32 seed, f64 seconds, u32 rate = 44100, dc::u16 channels = 2) {
    dc::formats::PcmAudio audio;
    audio.sample_rate = rate;
    audio.channels = channels;
    const auto frames = static_cast<usize>(seconds * rate);
    audio.samples.resize(frames * channels);
    u32 x = seed * 2654435761U + 7;
    u32 n = 99;  // The noise has its own generator, so that the notes do not depend on the sample rate.
    f64 f1 = 220.0;
    f64 f2 = 330.0;
    const auto step = static_cast<usize>(0.4 * rate);
    for (usize f = 0; f < frames; ++f) {
        if (f % step == 0) {
            x = x * 1103515245U + 12345;
            f1 = 220.0 * std::pow(2.0, static_cast<f64>((x >> 16) % 24) / 12.0);
            x = x * 1103515245U + 12345;
            f2 = 220.0 * std::pow(2.0, static_cast<f64>((x >> 16) % 24) / 12.0);
        }
        n = n * 1103515245U + 12345;
        const f64 noise = (static_cast<f64>((n >> 8) & 0xFFFF) / 65535.0 - 0.5) * 0.02;
        const f64 t = static_cast<f64>(f) / rate;
        const f64 v =
            0.3 * std::sin(2.0 * std::numbers::pi * f1 * t) + 0.2 * std::sin(2.0 * std::numbers::pi * f2 * t) + noise;
        for (usize c = 0; c < channels; ++c) {
            audio.samples[f * channels + c] = static_cast<f32>(v);
        }
    }
    return audio;
}

/// Gives the part of the items whose bits mostly agree at offset 0. Builds without Chromaprint and the media library
/// do not use it.
[[maybe_unused]] f64 agreement(const AudioFingerprint& a, const AudioFingerprint& b) {
    const usize n = std::min(a.items.size(), b.items.size());
    usize good = 0;
    for (usize i = 0; i < n; ++i) {
        good += std::popcount(a.items[i] ^ b.items[i]) <= 6 ? 1U : 0U;
    }
    return n == 0 ? 0.0 : static_cast<f64>(good) / static_cast<f64>(n);
}

}  // namespace

/// Without Chromaprint, the functions give unsupported.
TEST(Fingerprint, Availability) {
#ifdef DC_ANALYSIS_HAS_CHROMAPRINT
    EXPECT_TRUE(dc::analysis::has_fingerprints());
#else
    EXPECT_FALSE(dc::analysis::has_fingerprints());
    auto fp = dc::analysis::fingerprint_audio(melody(1, 10.0));
    ASSERT_FALSE(fp.ok());
    EXPECT_EQ(fp.error().code, dc::ErrorCode::unsupported);
#endif
}

#ifdef DC_ANALYSIS_HAS_CHROMAPRINT

/// The same audio gives the same fingerprint, also at a different sample rate, gain and channel count.
/// A different song gives a different fingerprint.
TEST(Fingerprint, SameAudioSameFingerprint) {
    auto a = dc::analysis::fingerprint_audio(melody(1, 30.0));
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_GT(a.value().items.size(), 150U);
    EXPECT_GT(a.value().item_ms, 0U);
    EXPECT_NEAR(a.value().duration_s, 30.0, 0.01);

    auto quiet = melody(1, 30.0, 48000, 1);
    for (auto& s : quiet.samples) {
        s *= 0.5F;
    }
    auto b = dc::analysis::fingerprint_audio(quiet);
    ASSERT_TRUE(b.ok());
    EXPECT_GT(agreement(a.value(), b.value()), 0.8);

    auto other = dc::analysis::fingerprint_audio(melody(2, 30.0));
    ASSERT_TRUE(other.ok());
    EXPECT_LT(agreement(a.value(), other.value()), 0.2);
}

/// More than two channels are mixed down, max_seconds limits the audio, and short audio gives no items.
TEST(Fingerprint, ChannelsLimitAndShortAudio) {
    auto surround = dc::analysis::fingerprint_audio(melody(3, 20.0, 44100, 6));
    ASSERT_TRUE(surround.ok());
    EXPECT_FALSE(surround.value().items.empty());

    dc::analysis::FingerprintOptions options;
    options.max_seconds = 10.0;
    auto limited = dc::analysis::fingerprint_audio(melody(3, 20.0), options);
    ASSERT_TRUE(limited.ok());
    EXPECT_NEAR(limited.value().duration_s, 10.0, 0.01);
    EXPECT_LT(limited.value().items.size(), surround.value().items.size());

    auto tiny = dc::analysis::fingerprint_audio(melody(3, 0.5));
    ASSERT_TRUE(tiny.ok());
    EXPECT_TRUE(tiny.value().items.empty());

    dc::formats::PcmAudio empty;
    empty.sample_rate = 0;
    EXPECT_FALSE(dc::analysis::fingerprint_audio(empty).ok());
}

/// The AcoustID text is URL-safe Base64.
TEST(Fingerprint, AcoustIdText) {
    auto fp = dc::analysis::fingerprint_audio(melody(4, 20.0));
    ASSERT_TRUE(fp.ok());
    auto text = dc::analysis::acoustid_text(fp.value());
    ASSERT_TRUE(text.ok());
    EXPECT_GT(text.value().size(), 20U);
    EXPECT_EQ(text.value().find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"),
              std::string::npos);
}

#ifdef DC_ANALYSIS_HAS_MEDIA
/// A WAV file and an MP3 file of the same audio give fingerprints that agree.
TEST(Fingerprint, SameSongInTwoFormats) {
    if (!dc::media::has_encoder(dc::media::Codec::mp3)) {
        GTEST_SKIP() << "This FFmpeg has no MP3 encoder.";
    }
    const auto folder = std::filesystem::temp_directory_path() / "dc_analysis_fingerprint";
    std::filesystem::create_directories(folder);
    const auto audio = melody(5, 30.0);
    const auto wav = folder / "song.wav";
    const auto mp3 = folder / "song.mp3";
    ASSERT_TRUE(dc::formats::write_wav(wav, audio, dc::formats::SampleFormat::int16).ok());
    dc::media::EncoderOptions options;
    options.codec = dc::media::Codec::mp3;
    options.bit_rate = 128000;
    ASSERT_TRUE(dc::media::encode_file(mp3, audio, options).ok());
    auto a = dc::analysis::fingerprint_file(wav);
    auto b = dc::analysis::fingerprint_file(mp3);
    ASSERT_TRUE(a.ok()) << a.error().message;
    ASSERT_TRUE(b.ok()) << b.error().message;
    // An MP3 starts with a short delay: compare at the best small shift.
    f64 best = 0.0;
    for (usize shift = 0; shift < 4; ++shift) {
        AudioFingerprint shifted = b.value();
        shifted.items.erase(shifted.items.begin(), shifted.items.begin() + static_cast<std::ptrdiff_t>(shift));
        best = std::max(best, agreement(a.value(), shifted));
    }
    EXPECT_GT(best, 0.7);
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}
#endif

#endif

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/waveform.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "analysis_test_util.hpp"

using dc::f32;
using dc::f64;
using dc::u8;
using dc::usize;

namespace {

using dc::analysis::decode_waveform;
using dc::analysis::encode_waveform;
using dc::analysis::overview;
using dc::analysis::Waveform;
using dc::analysis::WaveformBuilder;

/// Makes waveform data of a stereo sine with a frequency and an amplitude of 0.5, 2 s at 48 kHz.
Waveform waveform_of(f64 freq_hz) {
    const auto audio = dc::analysis::test::sine(48000, 2, freq_hz, 20.0 * std::log10(0.5), 2.0);
    WaveformBuilder builder(48000.0, 2);
    const std::span<const f32> all(audio.samples);
    // Blocks of an odd size, so the bins do not start at block edges.
    for (usize at = 0; at < all.size(); at += 2 * 1000) {
        builder.add(all.subspan(at, std::min<usize>(2 * 1000, all.size() - at)));
    }
    return builder.finish();
}

/// The default settings give 100 bins each second; min, max and rms follow the sine.
TEST(Waveform, BinsFollowTheLevel) {
    const auto w = waveform_of(1000.0);
    EXPECT_EQ(w.frames, 96000U);
    EXPECT_DOUBLE_EQ(w.frames_per_bin, 480.0);
    ASSERT_EQ(w.bins.size(), 200U);
    EXPECT_DOUBLE_EQ(w.duration_s(), 2.0);
    for (const auto& b : w.bins) {
        EXPECT_NEAR(b.max, 0.5F, 0.01F);
        EXPECT_NEAR(b.min, -0.5F, 0.01F);
        EXPECT_NEAR(b.rms, 0.5F / std::sqrt(2.0F), 0.01F);
    }
}

/// A low tone fills the low band, a high tone the high band, and a 1 kHz tone the mid band.
TEST(Waveform, BandsSplitTheSpectrum) {
    const auto bands_of = [](f64 freq) {
        const auto w = waveform_of(freq);
        return w.bins[w.bins.size() / 2];  // A bin after the filters settle.
    };
    const auto low = bands_of(60.0);
    EXPECT_GT(low.low, 0.45F);
    EXPECT_LT(low.mid, 0.15F);
    EXPECT_LT(low.high, 0.01F);

    const auto mid = bands_of(1000.0);
    EXPECT_GT(mid.mid, 0.4F);
    EXPECT_LT(mid.low, 0.05F);
    EXPECT_LT(mid.high, 0.15F);

    const auto high = bands_of(8000.0);
    EXPECT_GT(high.high, 0.45F);
    EXPECT_LT(high.low, 0.01F);
    EXPECT_LT(high.mid, 0.15F);
}

/// The last bin can be partial, and finish() starts a new waveform.
TEST(Waveform, PartialLastBinAndRestart) {
    WaveformBuilder builder(1000.0, 1, {.bins_per_second = 10.0});
    std::vector<f32> audio(250, 0.25F);
    builder.add(audio);
    const auto w = builder.finish();
    ASSERT_EQ(w.bins.size(), 3U);
    EXPECT_EQ(w.frames, 250U);
    EXPECT_FLOAT_EQ(w.bins[2].max, 0.25F);
    EXPECT_FLOAT_EQ(w.bins[2].rms, 0.25F);

    const auto empty = builder.finish();
    EXPECT_TRUE(empty.bins.empty());
    EXPECT_EQ(empty.frames, 0U);
}

/// overview() joins groups of bins: extremes for min and max, RMS for rms, largest for the bands.
TEST(Waveform, OverviewJoinsBins) {
    Waveform w;
    w.sample_rate = 48000.0;
    w.frames_per_bin = 480.0;
    w.frames = 4 * 480;
    w.bins = {{-0.1F, 0.2F, 0.3F, 0.1F, 0.2F, 0.3F},
              {-0.5F, 0.1F, 0.4F, 0.4F, 0.1F, 0.1F},
              {-0.2F, 0.9F, 0.0F, 0.0F, 0.0F, 0.6F},
              {-0.3F, 0.3F, 0.0F, 0.2F, 0.7F, 0.0F}};
    const auto o = overview(w, 2);
    ASSERT_EQ(o.bins.size(), 2U);
    EXPECT_DOUBLE_EQ(o.frames_per_bin, 960.0);
    EXPECT_EQ(o.frames, w.frames);
    EXPECT_FLOAT_EQ(o.bins[0].min, -0.5F);
    EXPECT_FLOAT_EQ(o.bins[0].max, 0.2F);
    EXPECT_NEAR(o.bins[0].rms, std::sqrt((0.09F + 0.16F) / 2.0F), 1e-6F);
    EXPECT_FLOAT_EQ(o.bins[0].low, 0.4F);
    EXPECT_FLOAT_EQ(o.bins[1].max, 0.9F);
    EXPECT_FLOAT_EQ(o.bins[1].mid, 0.7F);
    EXPECT_FLOAT_EQ(o.bins[1].high, 0.6F);

    EXPECT_EQ(overview(w, 0).bins.size(), 4U);
    EXPECT_EQ(overview(w, 10).bins.size(), 4U);

    const auto three = overview(waveform_of(1000.0), 3);
    ASSERT_EQ(three.bins.size(), 3U);
    EXPECT_NEAR(three.bins[1].max, 0.5F, 0.01F);
}

/// The compact form keeps the header exactly and the values to within one step.
TEST(Waveform, EncodeAndDecode) {
    const auto w = waveform_of(1000.0);
    const auto data = encode_waveform(w);
    EXPECT_EQ(data.size(), 32U + 6U * w.bins.size());
    EXPECT_EQ(data[0], 'D');
    EXPECT_EQ(data[3], 'F');
    const auto back = decode_waveform(data);
    ASSERT_TRUE(back.ok());
    const Waveform& d = back.value();
    EXPECT_EQ(d.sample_rate, w.sample_rate);
    EXPECT_EQ(d.frames_per_bin, w.frames_per_bin);
    EXPECT_EQ(d.frames, w.frames);
    ASSERT_EQ(d.bins.size(), w.bins.size());
    for (usize i = 0; i < d.bins.size(); ++i) {
        EXPECT_NEAR(d.bins[i].min, w.bins[i].min, 1.0F / 127.0F);
        EXPECT_NEAR(d.bins[i].max, w.bins[i].max, 1.0F / 127.0F);
        EXPECT_NEAR(d.bins[i].rms, w.bins[i].rms, 1.0F / 255.0F);
        EXPECT_NEAR(d.bins[i].mid, w.bins[i].mid, 1.0F / 255.0F);
    }
}

/// Values outside full scale are clamped in the compact form.
TEST(Waveform, EncodeClampsLoudValues) {
    Waveform w;
    w.sample_rate = 44100.0;
    w.frames_per_bin = 441.0;
    w.frames = 441;
    w.bins = {{-1.5F, 1.5F, 1.2F, 2.0F, 0.0F, 0.0F}};
    const auto back = decode_waveform(encode_waveform(w));
    ASSERT_TRUE(back.ok());
    EXPECT_FLOAT_EQ(back.value().bins[0].min, -1.0F);
    EXPECT_FLOAT_EQ(back.value().bins[0].max, 1.0F);
    EXPECT_FLOAT_EQ(back.value().bins[0].rms, 1.0F);
    EXPECT_FLOAT_EQ(back.value().bins[0].low, 1.0F);
}

/// decode_waveform() refuses data that is short, of another format or of the wrong length.
TEST(Waveform, DecodeRefusesBadData) {
    Waveform w;
    w.sample_rate = 48000.0;
    w.frames_per_bin = 480.0;
    w.bins.resize(2);
    const auto good = encode_waveform(w);

    EXPECT_FALSE(decode_waveform(std::span<const u8>(good).first(10)).ok());
    auto wrong_magic = good;
    wrong_magic[0] = 'X';
    EXPECT_FALSE(decode_waveform(wrong_magic).ok());
    auto wrong_version = good;
    wrong_version[4] = 2;
    EXPECT_FALSE(decode_waveform(wrong_version).ok());
    auto too_long = good;
    too_long.push_back(0);
    EXPECT_FALSE(decode_waveform(too_long).ok());
    auto huge_count = good;
    huge_count[31] = 0xFF;
    const auto bad = decode_waveform(huge_count);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, dc::ErrorCode::parse);
}

}  // namespace

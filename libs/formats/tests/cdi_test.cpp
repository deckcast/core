// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/cdi_audio.hpp>
#include <deckcast/formats/cdi_image.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

namespace dc::formats {
namespace {

/// Gives the signal-to-error ratio in dB of a decoded signal against the source.
double snr_db(const std::vector<s16>& ref, const std::vector<s16>& got) {
    double sig = 0;
    double err = 0;
    for (usize i = 0; i < ref.size(); ++i) {
        sig += static_cast<double>(ref[i]) * ref[i];
        const double e = static_cast<double>(ref[i]) - got[i];
        err += e * e;
    }
    return 10.0 * std::log10(sig / std::max(err, 1.0));
}

/// Encodes and decodes 4 sectors of a two-tone signal and gives the SNR.
double round_trip(CdiAudioFormat f) {
    const u32 ch = f.stereo ? 2 : 1;
    const u32 per = f.samples_per_sector() * ch;
    std::vector<s16> src(static_cast<usize>(per) * 4);
    for (usize i = 0; i < src.size() / ch; ++i) {
        const double t = static_cast<double>(i) / f.sample_rate();
        for (u32 c = 0; c < ch; ++c) {
            src[i * ch + c] = static_cast<s16>(9000 * std::sin(2 * std::numbers::pi * (440 + 220 * c) * t) +
                                               4000 * std::sin(2 * std::numbers::pi * 1500 * t));
        }
    }
    CdiAdpcmEncoder enc(f);
    CdiAdpcmDecoder dec(f);
    std::vector<s16> out(src.size());
    std::array<u8, kCdiAudioBlock> block{};
    for (u32 s = 0; s < 4; ++s) {
        enc.encode(std::span<const s16>(src.data() + static_cast<usize>(s) * per, per), block);
        dec.decode(block, std::span<s16>(out.data() + static_cast<usize>(s) * per, per));
    }
    return snr_db(src, out);
}

/// Checks the coding byte and the rates of each format.
TEST(CdiAudio, FormatsAndCodingBytes) {
    const CdiAudioFormat cm{CdiAudioLevel::c, false, false};
    EXPECT_EQ(cm.coding(), 0x04);
    EXPECT_EQ(cm.sample_rate(), 18900U);
    EXPECT_EQ(cm.samples_per_sector(), 4032U);
    EXPECT_EQ(cm.sector_interleave(), 16U);
    const CdiAudioFormat as{CdiAudioLevel::a, true, true};
    EXPECT_EQ(as.coding(), 0x51);
    EXPECT_EQ(as.samples_per_sector(), 1008U);
    EXPECT_EQ(as.sector_interleave(), 2U);
    EXPECT_EQ(CdiAudioFormat{CdiAudioLevel::b}.sector_interleave(), 8U);
    for (const u8 c : std::vector<u8>{0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x41, 0x55}) {
        auto f = cdi_audio_format(c);
        if (c == 0x55) {
            EXPECT_FALSE(f.ok());
            continue;
        }
        ASSERT_TRUE(f.ok()) << int(c);
        EXPECT_EQ(f.value().coding(), c);
    }
    EXPECT_FALSE(cdi_audio_format(0x7F).ok());  // A digital video sector, not ADPCM.
    EXPECT_FALSE(cdi_audio_format(0x02).ok());
}

/// Checks that each level round-trips with a usable signal-to-error ratio.
TEST(CdiAudio, RoundTripEachLevel) {
    EXPECT_GT(round_trip({CdiAudioLevel::a, false, false}), 40.0);
    EXPECT_GT(round_trip({CdiAudioLevel::a, true, false}), 40.0);
    EXPECT_GT(round_trip({CdiAudioLevel::b, false, false}), 20.0);
    EXPECT_GT(round_trip({CdiAudioLevel::b, true, false}), 20.0);
    EXPECT_GT(round_trip({CdiAudioLevel::c, false, false}), 20.0);
    EXPECT_GT(round_trip({CdiAudioLevel::c, true, false}), 20.0);
}

/// Checks the layout: parameters stored 2 or 4 times, and the padding of a short input.
TEST(CdiAudio, BlockLayout) {
    std::vector<s16> src(100, 1000);
    std::array<u8, kCdiAudioBlock> block{};
    CdiAdpcmEncoder enc({CdiAudioLevel::c, false, false});
    enc.encode(src, block);
    for (u32 g = 0; g < 18; ++g) {
        const u8* sg = block.data() + g * 128;
        for (u32 i = 0; i < 4; ++i) {
            EXPECT_EQ(sg[i], sg[i + 4]);
            EXPECT_EQ(sg[i + 8], sg[i + 12]);
        }
    }
    CdiAdpcmEncoder enc_a({CdiAudioLevel::a, false, false});
    enc_a.encode(src, block);
    for (u32 i = 0; i < 4; ++i) {
        EXPECT_EQ(block[i], block[i + 4]);
        EXPECT_EQ(block[i], block[i + 12]);
    }
}

/// Gives a 64 × 8 colour bar picture.
std::vector<u8> bars(u32 w, u32 h) {
    const u8 colours[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                              {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};
    std::vector<u8> rgb(static_cast<usize>(w) * h * 3);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const auto* c = colours[x * 8 / w];
            for (usize k = 0; k < 3; ++k) {
                rgb[(static_cast<usize>(y) * w + x) * 3 + k] = c[k];
            }
        }
    }
    return rgb;
}

/// Checks that DYUV keeps the middle of each colour bar close to the source.
TEST(CdiImage, DyuvRoundTrip) {
    const u32 w = 384;
    const u32 h = 4;
    const auto rgb = bars(w, h);
    auto img = encode_dyuv(rgb, w, h);
    ASSERT_TRUE(img.ok());
    EXPECT_EQ(img.value().pixels.size(), static_cast<usize>(w) * h);
    const auto back = decode_dyuv(img.value());
    for (u32 bar = 0; bar < 8; ++bar) {
        const usize x = bar * (w / 8) + w / 16;
        for (usize k = 0; k < 3; ++k) {
            EXPECT_NEAR(back[(w + x) * 3 + k], rgb[(w + x) * 3 + k], 12) << "bar " << bar;
        }
    }
    EXPECT_FALSE(encode_dyuv(rgb, 383, 1).ok());
}

/// Checks that the DYUV encoder never leaves 0 to 255 on a hard edge pattern.
TEST(CdiImage, DyuvNoWraparound) {
    std::vector<u8> rgb(64 * 3);
    for (usize i = 0; i < 64; ++i) {
        const u8 v = (i % 2) != 0 ? u8{255} : u8{0};
        rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = v;
    }
    auto img = encode_dyuv(rgb, 64, 1).value();
    const auto back = decode_dyuv(img);
    // A wraparound would give white where the source is black at the left edge.
    EXPECT_LT(back[0], 128);
}

/// Checks the round trip of each indexed coding with random lines that end with two equal pixels.
TEST(CdiImage, ClutAndRunLengthRoundTrip) {
    std::mt19937 rng(7);
    const u32 w = 384;
    const u32 h = 20;
    for (const auto coding :
         {CdiClutCoding::clut4, CdiClutCoding::clut7, CdiClutCoding::clut8, CdiClutCoding::rl3, CdiClutCoding::rl7}) {
        const u32 colours = cdi_clut_colours(coding);
        std::vector<u8> idx(static_cast<usize>(w) * h);
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                // Long runs, short runs and single pixels.
                const u32 run = y % 3 == 0 ? 300 : (y % 3 == 1 ? 3 : 1);
                idx[y * w + x] = static_cast<u8>((x / run + y) % colours);
            }
            // RL7 needs the last two pixels equal, RL3 the last two pairs.
            for (u32 k = 1; k <= 3; ++k) {
                idx[y * w + w - k] = idx[y * w + w - 4];
            }
        }
        auto enc = encode_clut(idx, w, h, coding);
        ASSERT_TRUE(enc.ok());
        auto dec = decode_clut(enc.value(), w, h, coding);
        ASSERT_TRUE(dec.ok()) << static_cast<int>(coding);
        EXPECT_EQ(dec.value(), idx) << static_cast<int>(coding);
    }
    (void)rng;
}

/// Checks that RL7 runs longer than 255 split without a forbidden length of 1.
TEST(CdiImage, Rl7LongRuns) {
    const u32 w = 768;
    std::vector<u8> idx(w, 5);
    idx[0] = 1;
    for (u32 x = 1; x < 257; ++x) {
        idx[x] = 9;  // A run of 256.
    }
    auto enc = encode_clut(idx, w, 1, CdiClutCoding::rl7).value();
    for (usize i = 0; i + 1 < enc.size(); ++i) {
        if ((enc[i] & 0x80) != 0) {
            EXPECT_NE(enc[i + 1], 1);
            ++i;
        }
    }
    EXPECT_EQ(decode_clut(enc, w, 1, CdiClutCoding::rl7).value(), idx);
    std::vector<u8> bad{0x85, 0x01};
    EXPECT_FALSE(decode_clut(bad, 4, 1, CdiClutCoding::rl7).ok());
    std::vector<u8> no_end{1, 2, 3, 4};
    EXPECT_FALSE(decode_clut(no_end, 4, 1, CdiClutCoding::rl7).ok());
}

/// Checks that RL7 makes the last two pixels equal.
TEST(CdiImage, Rl7FixesLineEnd) {
    std::vector<u8> idx{1, 2, 3, 4};
    auto dec = decode_clut(encode_clut(idx, 4, 1, CdiClutCoding::rl7).value(), 4, 1, CdiClutCoding::rl7).value();
    EXPECT_EQ(dec, (std::vector<u8>{1, 2, 3, 3}));
}

/// Checks the palette of a picture with 8 colours, and the RGB555 round trip.
TEST(CdiImage, PaletteAndRgb555) {
    const auto rgb = bars(64, 2);
    const auto pal = make_palette(rgb, 8);
    ASSERT_EQ(pal.size(), 8U);
    const auto idx = map_to_palette(rgb, pal);
    for (usize i = 0; i < idx.size(); ++i) {
        EXPECT_EQ(pal[idx[i]], (Rgb8{rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]}));
    }
    const auto back = decode_rgb555(encode_rgb555(rgb, 64, 2), 64, 2);
    for (usize i = 0; i < rgb.size(); ++i) {
        EXPECT_NEAR(back[i], rgb[i], 10);
    }
}

}  // namespace
}  // namespace dc::formats

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/stems.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <vector>

using dc::f32;

namespace {

using dc::stems::Stem;
using dc::stems::StemSet;

/// Each stem has a name, and the name gives the stem again. The case of the name is ignored.
TEST(Stems, NamesRoundTrip) {
    for (const Stem s :
         {Stem::vocals, Stem::drums, Stem::bass, Stem::other, Stem::instrumental, Stem::guitar, Stem::piano}) {
        const auto parsed = dc::stems::parse_stem(dc::stems::to_string(s));
        ASSERT_TRUE(parsed.has_value());
        EXPECT_EQ(*parsed, s);
    }
    EXPECT_EQ(dc::stems::parse_stem("Instrumental"), Stem::instrumental);
    EXPECT_EQ(dc::stems::parse_stem("VOCALS"), Stem::vocals);
    EXPECT_FALSE(dc::stems::parse_stem("kazoo").has_value());
}

/// The presets know the MDX-Net models of the project by file name, with or without a folder.
TEST(Stems, MdxPresets) {
    const auto hq = dc::stems::mdx_preset("models/UVR-MDX-NET-Inst_HQ_3.onnx");
    ASSERT_TRUE(hq.has_value());
    EXPECT_EQ(hq->n_fft, 6144U);
    EXPECT_EQ(hq->dim_f, 3072U);
    EXPECT_EQ(hq->dim_t, 256U);
    EXPECT_FLOAT_EQ(hq->compensate, 1.022F);
    EXPECT_EQ(hq->primary, Stem::instrumental);
    EXPECT_EQ(hq->secondary, Stem::vocals);

    const auto hq4 = dc::stems::mdx_preset("UVR-MDX-NET-Inst_HQ_4.onnx");
    ASSERT_TRUE(hq4.has_value());
    EXPECT_EQ(hq4->n_fft, 5120U);
    EXPECT_EQ(hq4->dim_f, 2560U);
    EXPECT_FLOAT_EQ(hq4->compensate, 1.019F);
    EXPECT_EQ(hq4->primary, Stem::instrumental);

    const auto hq5 = dc::stems::mdx_preset("/models/UVR-MDX-NET-Inst_HQ_5.onnx");
    ASSERT_TRUE(hq5.has_value());
    EXPECT_EQ(hq5->n_fft, 5120U);
    EXPECT_EQ(hq5->dim_f, 2560U);
    EXPECT_FLOAT_EQ(hq5->compensate, 1.01F);

    const auto kara = dc::stems::mdx_preset("C:\\Models\\uvr_mdxnet_kara_2.onnx");
    ASSERT_TRUE(kara.has_value());
    EXPECT_EQ(kara->n_fft, 5120U);
    EXPECT_EQ(kara->dim_f, 2048U);
    EXPECT_FLOAT_EQ(kara->compensate, 1.065F);

    EXPECT_FALSE(dc::stems::mdx_preset("unknown.onnx").has_value());
}

/// find() gives the samples of a stem in the set, and nullptr for other stems.
TEST(Stems, FindGivesTheStem) {
    StemSet set;
    set.frames = 1;
    set.stems.push_back({Stem::vocals, {1.0F, 2.0F}});
    ASSERT_NE(set.find(Stem::vocals), nullptr);
    EXPECT_EQ((*set.find(Stem::vocals))[1], 2.0F);
    EXPECT_EQ(set.find(Stem::drums), nullptr);
}

/// Without vocals is the instrumental stem when there is one, otherwise the sum of the stems
/// that are not vocals.
TEST(Stems, WithoutVocals) {
    StemSet four;
    four.frames = 1;
    four.stems = {{Stem::drums, {1.0F, 1.0F}},
                  {Stem::bass, {2.0F, 2.0F}},
                  {Stem::other, {3.0F, 4.0F}},
                  {Stem::vocals, {10.0F, 10.0F}}};
    const auto sum = dc::stems::without_vocals(four);
    ASSERT_TRUE(sum.has_value());
    EXPECT_EQ(*sum, (std::vector<f32>{6.0F, 7.0F}));

    StemSet two;
    two.frames = 1;
    two.stems = {{Stem::instrumental, {0.5F, 0.25F}}, {Stem::vocals, {1.0F, 1.0F}}};
    EXPECT_EQ(*dc::stems::without_vocals(two), (std::vector<f32>{0.5F, 0.25F}));

    StemSet vocals_only;
    vocals_only.stems = {{Stem::vocals, {1.0F, 1.0F}}};
    EXPECT_FALSE(dc::stems::without_vocals(vocals_only).has_value());
}

}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/stems/stems.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "stems_test_util.hpp"

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::stems::Stem;
using dc::stems::test::model;
using dc::stems::test::snr_db;

/// The gain of each stem of the Demucs test models (spectrogram gain + time gain).
constexpr f32 drums_gain = 0.6F;   // Time branch only: exact.
constexpr f32 bass_gain = 0.3F;    // 0.2 + 0.1
constexpr f32 other_gain = 0.45F;  // 0.3 + 0.15
constexpr f32 vocals_gain = 0.6F;  // 0.4 + 0.2

/// Opens the 4-stem Demucs test model.
std::unique_ptr<dc::stems::Separator> open_four(const dc::stems::DemucsOptions& options = {}) {
    const std::vector<std::filesystem::path> files{model("demucs_4stem.onnx")};
    auto r = dc::stems::open_demucs(files, options);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return r.ok() ? std::move(r).value() : nullptr;
}

/// The model facts come from the metadata of the file.
TEST(DemucsSeparator, Info) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    EXPECT_EQ(sep->info().engine, dc::stems::Engine::demucs);
    EXPECT_EQ(sep->info().name, "demucs_test");
    EXPECT_EQ(sep->info().stems, (std::vector<Stem>{Stem::drums, Stem::bass, Stem::other, Stem::vocals}));
}

/// Each stem is the mix times the gain of the test model. The drums use only the time branch, so
/// they are exact. The other stems go through the STFT, which is not exact at the segment ends,
/// as in Demucs.
TEST(DemucsSeparator, SeparatesWithTheModelGains) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    const usize frames = 50000;  // 4 segments with overlap, and a short last segment.
    const auto mix = dc::stems::test::music(frames, 2);
    auto r = sep->separate(mix, 2, 44100);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& set = r.value();
    EXPECT_EQ(set.frames, frames);
    EXPECT_EQ(set.channels, 2U);
    ASSERT_EQ(set.stems.size(), 4U);
    for (const auto& s : set.stems) {
        ASSERT_EQ(s.samples.size(), 2 * frames);
    }
    EXPECT_GT(snr_db(dc::stems::test::demucs_expected(mix, drums_gain), *set.find(Stem::drums), 0, 2 * frames), 90.0);
    EXPECT_GT(snr_db(dc::stems::test::demucs_expected(mix, bass_gain), *set.find(Stem::bass), 0, 2 * frames), 20.0);
    EXPECT_GT(snr_db(dc::stems::test::demucs_expected(mix, other_gain), *set.find(Stem::other), 0, 2 * frames), 20.0);
    EXPECT_GT(snr_db(dc::stems::test::demucs_expected(mix, vocals_gain), *set.find(Stem::vocals), 0, 2 * frames), 20.0);
}

/// Only the wanted stems are in the result.
TEST(DemucsSeparator, KeepsOnlyWantedStems) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    const auto mix = dc::stems::test::music(20000, 2);
    const Stem wanted[] = {Stem::vocals};
    auto r = sep->separate(mix, 2, 44100, wanted);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value().stems.size(), 1U);
    EXPECT_EQ(r.value().stems[0].stem, Stem::vocals);
}

/// A bag runs only the files of the wanted stems, and gives the same stems as one file.
TEST(DemucsSeparator, BagRunsOnlyTheNeededModels) {
    const std::vector<std::filesystem::path> files{model("demucs_bag-drums-bass-other.onnx"),
                                                   model("demucs_bag-vocals.onnx")};
    auto bag = dc::stems::open_demucs(files);
    ASSERT_TRUE(bag.ok()) << bag.error().message;
    EXPECT_EQ(bag.value()->info().stems, (std::vector<Stem>{Stem::drums, Stem::bass, Stem::other, Stem::vocals}));
    auto four = open_four();
    ASSERT_NE(four, nullptr);

    const auto mix = dc::stems::test::music(30000, 2);
    const Stem wanted[] = {Stem::vocals};
    f64 last = 0.0;
    usize calls = 0;
    auto r = bag.value()->separate(mix, 2, 44100, wanted, [&](f64 fraction) {
        EXPECT_GE(fraction, last);
        last = fraction;
        ++calls;
        return true;
    });
    ASSERT_TRUE(r.ok());
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_EQ(calls, 3U);  // 3 segments, one model.
    auto all = four->separate(mix, 2, 44100);
    ASSERT_TRUE(all.ok());
    EXPECT_EQ(*r.value().find(Stem::vocals), *all.value().find(Stem::vocals));
}

/// Two files that give the same stem do not form one model.
TEST(DemucsSeparator, RejectsTwoFilesForOneStem) {
    const std::vector<std::filesystem::path> files{model("demucs_4stem.onnx"), model("demucs_bag-vocals.onnx")};
    auto r = dc::stems::open_demucs(files);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::invalid_argument);
}

/// A missing file gives not_found, and a model that is not a Demucs model gives parse.
TEST(DemucsSeparator, RejectsBadFiles) {
    const std::vector<std::filesystem::path> missing{model("no-such-model.onnx")};
    auto r = dc::stems::open_demucs(missing);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::not_found);

    const std::vector<std::filesystem::path> mdx{model("mdx_half.onnx")};
    r = dc::stems::open_demucs(mdx);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);

    EXPECT_FALSE(dc::stems::open_demucs({}).ok());
}

/// Mono audio is used as the same audio in both channels.
TEST(DemucsSeparator, AcceptsMono) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    const auto mono = dc::stems::test::music(20000, 1);
    auto r = sep->separate(mono, 1, 44100);
    ASSERT_TRUE(r.ok());
    const auto& drums = *r.value().find(Stem::drums);
    ASSERT_EQ(drums.size(), 40000U);
    const auto want = dc::stems::test::demucs_expected(mono, drums_gain);
    EXPECT_NEAR(drums[2 * 1000], want[1000], 1e-5);
    EXPECT_NEAR(drums[2 * 1000 + 1], want[1000], 1e-5);
}

/// Shifts move the audio in time; the time branch stays exact.
TEST(DemucsSeparator, ShiftsKeepTheResult) {
    dc::stems::DemucsOptions options;
    options.shifts = 2;
    auto sep = open_four(options);
    ASSERT_NE(sep, nullptr);
    const auto mix = dc::stems::test::music(30000, 2);
    auto r = sep->separate(mix, 2, 44100);
    ASSERT_TRUE(r.ok());
    EXPECT_GT(snr_db(dc::stems::test::demucs_expected(mix, drums_gain), *r.value().find(Stem::drums), 0, 60000), 90.0);
}

/// Other sample rates and channel counts are refused, and a progress callback can cancel.
TEST(DemucsSeparator, RefusesBadInputAndCancels) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    const auto mix = dc::stems::test::music(30000, 2);
    auto r = sep->separate(mix, 2, 48000);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::invalid_argument);
    r = sep->separate(dc::stems::test::music(1000, 3), 3, 44100);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::invalid_argument);
    r = sep->separate(mix, 2, 44100, {}, [](f64) { return false; });
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::conflict);
}

/// Empty audio gives empty stems.
TEST(DemucsSeparator, EmptyAudio) {
    auto sep = open_four();
    ASSERT_NE(sep, nullptr);
    auto r = sep->separate({}, 2, 44100);
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().frames, 0U);
    EXPECT_EQ(r.value().stems.size(), 4U);
}

/// The settings of the MDX-Net test model.
dc::stems::MdxOptions half_options() {
    dc::stems::MdxOptions options;
    options.n_fft = 2048;
    options.dim_f = 1024;
    options.dim_t = 16;
    options.compensate = 1.5F;
    options.primary = Stem::instrumental;
    options.secondary = Stem::vocals;
    return options;
}

/// The primary stem is the model output (half) times the compensation, and the secondary stem is
/// the mix minus the primary stem.
TEST(MdxSeparator, SeparatesWithTheModelGain) {
    auto sep = dc::stems::open_mdx(model("mdx_half.onnx"), half_options());
    ASSERT_TRUE(sep.ok()) << sep.error().message;
    EXPECT_EQ(sep.value()->info().engine, dc::stems::Engine::mdx);
    EXPECT_EQ(sep.value()->info().name, "mdx_half");
    EXPECT_EQ(sep.value()->info().stems, (std::vector<Stem>{Stem::instrumental, Stem::vocals}));
    const usize frames = 70000;  // Several chunks of 15360 samples.
    const auto mix = dc::stems::test::sine(frames, 2, 1000.0, 0.5);
    auto r = sep.value()->separate(mix, 2, 44100);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& primary = *r.value().find(Stem::instrumental);
    const auto& secondary = *r.value().find(Stem::vocals);
    // The sine starts and stops suddenly, which the band limits change a little at the ends.
    EXPECT_GT(snr_db(dc::stems::test::scaled(mix, 0.75F), primary, 2 * 2048, 2 * (frames - 2048)), 50.0);
    for (usize i = 0; i < mix.size(); ++i) {
        ASSERT_NEAR(primary[i] + secondary[i], mix[i], 1e-6) << i;
    }
}

/// With denoise, the model also runs on the inverted input; a linear model gives the same result.
TEST(MdxSeparator, DenoiseKeepsALinearModel) {
    auto options = half_options();
    options.denoise = true;
    auto sep = dc::stems::open_mdx(model("mdx_half.onnx"), options);
    ASSERT_TRUE(sep.ok());
    const auto mix = dc::stems::test::sine(40000, 1, 440.0, 0.5);
    const Stem wanted[] = {Stem::instrumental};
    auto r = sep.value()->separate(mix, 1, 44100, wanted);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value().stems.size(), 1U);
    const auto& primary = r.value().stems[0].samples;
    ASSERT_EQ(primary.size(), 80000U);
    EXPECT_NEAR(primary[2 * 20000], 0.75F * mix[20000], 1e-3);
}

/// Settings that do not agree with the model input are refused.
TEST(MdxSeparator, RejectsWrongSettings) {
    auto options = half_options();
    options.dim_f = 512;
    auto r = dc::stems::open_mdx(model("mdx_half.onnx"), options);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::parse);
    options = half_options();
    options.secondary = options.primary;
    EXPECT_EQ(dc::stems::open_mdx(model("mdx_half.onnx"), options).error().code, ErrorCode::invalid_argument);
}

/// open_separator tries Demucs first for the best quality, and uses MDX-Net when Demucs does not
/// open. For fast, it uses MDX-Net first.
TEST(OpenSeparator, FallsBack) {
    dc::stems::ModelFiles files;
    files.demucs = {model("no-such-demucs.onnx")};
    files.mdx = model("mdx_half.onnx");
    files.mdx_options = half_options();
    auto best = dc::stems::open_separator(files, dc::stems::Quality::best);
    ASSERT_TRUE(best.ok());
    EXPECT_EQ(best.value()->info().engine, dc::stems::Engine::mdx);

    files.demucs = {model("demucs_4stem.onnx")};
    best = dc::stems::open_separator(files, dc::stems::Quality::best);
    ASSERT_TRUE(best.ok());
    EXPECT_EQ(best.value()->info().engine, dc::stems::Engine::demucs);
    auto fast = dc::stems::open_separator(files, dc::stems::Quality::fast);
    ASSERT_TRUE(fast.ok());
    EXPECT_EQ(fast.value()->info().engine, dc::stems::Engine::mdx);

    // An MDX-Net file with no settings and an unknown name does not open.
    files.mdx_options.reset();
    fast = dc::stems::open_separator(files, dc::stems::Quality::fast);
    ASSERT_TRUE(fast.ok());
    EXPECT_EQ(fast.value()->info().engine, dc::stems::Engine::demucs);

    auto none = dc::stems::open_separator({}, dc::stems::Quality::best);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::not_found);
}

/// With real models in the folder of DC_TEST_STEMS_MODELS (htdemucs.onnx, or the 4
/// htdemucs_ft-*.onnx files, and UVR-MDX-NET-Inst_HQ_3.onnx), the stems of a test mix add up to
/// the mix. The test is skipped without the variable. CI gets the files from the stem-models
/// release.
TEST(RealModels, StemsAddUpToTheMix) {
    const auto dir = dc::stems::test::environment("DC_TEST_STEMS_MODELS");
    if (!dir) {
        GTEST_SKIP() << "Set DC_TEST_STEMS_MODELS to a folder with real models";
    }
    const std::filesystem::path folder(*dir);
    const auto mix = dc::stems::test::music(44100 * 10, 2);
    std::vector<std::filesystem::path> demucs;
    if (std::filesystem::exists(folder / "htdemucs.onnx")) {
        demucs.push_back(folder / "htdemucs.onnx");
    }
    for (const char* name :
         {"htdemucs_ft-drums.onnx", "htdemucs_ft-bass.onnx", "htdemucs_ft-other.onnx", "htdemucs_ft-vocals.onnx"}) {
        if (std::filesystem::exists(folder / name)) {
            demucs.push_back(folder / name);
        }
    }
    if (demucs.size() == 1 || demucs.size() == 4) {
        auto sep = dc::stems::open_demucs(demucs);
        ASSERT_TRUE(sep.ok()) << sep.error().message;
        auto r = sep.value()->separate(mix, 2, 44100);
        ASSERT_TRUE(r.ok()) << r.error().message;
        std::vector<f32> sum(mix.size(), 0.0F);
        for (const auto& s : r.value().stems) {
            for (usize i = 0; i < sum.size(); ++i) {
                sum[i] += s.samples[i];
            }
        }
        EXPECT_GT(snr_db(mix, sum, 0, mix.size()), 10.0);
    }
    const auto hq = folder / "UVR-MDX-NET-Inst_HQ_3.onnx";
    if (std::filesystem::exists(hq)) {
        auto sep = dc::stems::open_mdx(hq, *dc::stems::mdx_preset(hq.filename().string()));
        ASSERT_TRUE(sep.ok()) << sep.error().message;
        auto r = sep.value()->separate(mix, 2, 44100);
        ASSERT_TRUE(r.ok()) << r.error().message;
        EXPECT_EQ(r.value().stems.size(), 2U);
    }
}

}  // namespace

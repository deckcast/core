// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <ostream>
#include <string>
#include <vector>

// Compares dc_dsp output with reference files from tools/make_dsp_golden.py. That script uses
// NumPy and SciPy, so the reference does not share code with the C++ implementation.

using dc::f32;
using dc::f64;
using dc::usize;

namespace {

/// The largest permitted difference from the reference: -96 dBFS, the 16-bit noise floor.
constexpr f64 tolerance = 1.0 / 65536.0;

/// Gives the path of a file in the golden folder.
std::filesystem::path golden(const std::string& name) {
    return std::filesystem::path(DC_DSP_GOLDEN_DIR) / name;
}

/// One golden case: a filter and its reference file.
struct BiquadCase {
    const char* file;          ///< The reference file name.
    dc::dsp::BiquadType type;  ///< The filter type.
    f64 freq;                  ///< The corner or centre frequency in Hz.
    f64 q;                     ///< The quality factor.
    f64 gain_db;               ///< The gain for peaking and shelf filters.
};

/// Writes a case for gtest messages: its reference file name.
void PrintTo(const BiquadCase& c, std::ostream* out) {
    *out << c.file;
}

/// Gives the name of a case for the test name.
std::string case_name(const testing::TestParamInfo<BiquadCase>& info) {
    std::string name = info.param.file;
    name = name.substr(7, name.size() - 7 - 4);  // Remove "biquad_" and ".wav".
    return name;
}

class BiquadGolden : public testing::TestWithParam<BiquadCase> {};

/// Checks that the filter output agrees with the SciPy reference to -96 dBFS.
TEST_P(BiquadGolden, MatchesReference) {
    const BiquadCase& c = GetParam();
    auto input = dc::formats::read_wav(golden("input.wav"));
    ASSERT_TRUE(input.ok()) << input.error().message;
    auto expected = dc::formats::read_wav(golden(c.file));
    ASSERT_TRUE(expected.ok()) << expected.error().message;
    ASSERT_EQ(input.value().samples.size(), expected.value().samples.size());

    std::vector<f32> audio = input.value().samples;
    dc::dsp::Biquad filter;
    filter.set(dc::dsp::make_biquad(c.type, input.value().sample_rate, c.freq, c.q, c.gain_db));
    // Process in blocks of 256 stereo frames, as the audio thread does, to test the kept filter state.
    for (usize first = 0; first < audio.size(); first += 512) {
        const usize count = std::min<usize>(512, audio.size() - first);
        filter.process(std::span<f32>(audio.data() + first, count), 2);
    }

    f64 worst = 0.0;
    usize worst_index = 0;
    for (usize i = 0; i < audio.size(); ++i) {
        const f64 error = std::abs(static_cast<f64>(audio[i]) - expected.value().samples[i]);
        if (error > worst) {
            worst = error;
            worst_index = i;
        }
    }
    RecordProperty("worst_error_dbfs", std::to_string(20.0 * std::log10(worst + 1e-30)));
    EXPECT_LE(worst, tolerance) << "largest error " << 20.0 * std::log10(worst + 1e-30) << " dBFS at sample "
                                << worst_index;
}

/// The golden cases. tools/make_dsp_golden.py has the same list.
const BiquadCase biquad_cases[] = {
    BiquadCase{"biquad_lowpass_1k.wav", dc::dsp::BiquadType::lowpass, 1000.0, 1.0 / std::numbers::sqrt2, 0.0},
    BiquadCase{"biquad_highpass_200.wav", dc::dsp::BiquadType::highpass, 200.0, 1.0 / std::numbers::sqrt2, 0.0},
    BiquadCase{"biquad_bandpass_2k.wav", dc::dsp::BiquadType::bandpass, 2000.0, 2.0, 0.0},
    BiquadCase{"biquad_notch_50.wav", dc::dsp::BiquadType::notch, 50.0, 5.0, 0.0},
    BiquadCase{"biquad_peaking_1k_plus6.wav", dc::dsp::BiquadType::peaking, 1000.0, 1.0, 6.0},
    BiquadCase{"biquad_low_shelf_100_minus12.wav", dc::dsp::BiquadType::low_shelf, 100.0, 0.7, -12.0},
    BiquadCase{"biquad_high_shelf_8k_plus4.wav", dc::dsp::BiquadType::high_shelf, 8000.0, 0.7, 4.0}};

INSTANTIATE_TEST_SUITE_P(Dsp, BiquadGolden, testing::ValuesIn(biquad_cases), case_name);

}  // namespace

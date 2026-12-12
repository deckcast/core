// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests: each card of the gallery is rendered with the CPU renderer and compared with a stored PNG.
// To make new golden images after an intended change, run the tests with DC_UI_UPDATE_GOLDEN=1 and check the
// new PNG files in tests/golden before you commit them.

#include <deckcast/base/types.hpp>

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

#include "gallery.hpp"

namespace dc::ui {
namespace {

/// Tells if the environment variable DC_UI_UPDATE_GOLDEN has the value 1.
bool update_requested() {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, "DC_UI_UPDATE_GOLDEN") != 0 || buffer == nullptr) {
        return false;
    }
    const bool on = std::string(buffer) == "1";
    std::free(buffer);
    return on;
#else
    const char* value =
        std::getenv("DC_UI_UPDATE_GOLDEN");  // NOLINT(concurrency-mt-unsafe): the tests do not set variables.
    return value != nullptr && std::string(value) == "1";
#endif
}

/// A channel difference up to this value is not a difference. Anti-aliased edges differ a little
/// between compilers and CPUs (fused multiply-add on ARM), and between FreeType and HarfBuzz versions.
constexpr int kTolerance = 48;

/// The largest part of the pixels that can differ by more than kTolerance.
constexpr f64 kMaxFraction = 0.004;

/// One golden case: a card, a theme and a scale.
struct GoldenCase {
    gallery::Entry entry;
    Theme theme;
    f32 scale;

    /// Gives the file name of the golden image.
    [[nodiscard]] std::string file_name() const {
        std::string name = entry.name + "_" + gallery::theme_name(theme);
        if (scale != 1.0f) {
            name += "@" + std::to_string(static_cast<int>(scale)) + "x";
        }
        return name + ".png";
    }
};

/// Gives the test name for a case: letters, digits and underscores only.
std::string case_name(const ::testing::TestParamInfo<GoldenCase>& info) {
    std::string name = info.param.file_name();
    name = name.substr(0, name.size() - 4);
    for (char& c : name) {
        if (!std::isalnum(static_cast<unsigned char>(c))) {
            c = '_';
        }
    }
    return name;
}

/// Gives all cases: every card in dark Floor and light Ripper, and three cards at 200%.
std::vector<GoldenCase> all_cases() {
    std::vector<GoldenCase> cases;
    const Theme dark = Theme::make(Product::floor, Mode::dark);
    const Theme light = Theme::make(Product::ripper, Mode::light);
    for (const auto& e : gallery::entries()) {
        cases.push_back({e, dark, 1});
        cases.push_back({e, light, 1});
        if (e.name == "buttons" || e.name == "knobs" || e.name == "images") {
            cases.push_back({e, dark, 2});
        }
    }
    // The primary button in the accent of each product.
    for (Product p : {Product::deckcast, Product::air, Product::label, Product::vox}) {
        cases.push_back({gallery::entries().front(), Theme::make(p, Mode::dark), 1});
    }
    return cases;
}

class Golden : public ::testing::TestWithParam<GoldenCase> {};

/// Renders a card and compares it with its golden image.
TEST_P(Golden, MatchesStoredImage) {
    const GoldenCase& c = GetParam();
    const Image actual = gallery::render(c.entry, c.theme, c.scale);
    const std::filesystem::path golden = std::filesystem::path(DC_UI_GOLDEN_DIR) / c.file_name();

    if (update_requested()) {
        ASSERT_TRUE(write_png(actual, golden).ok());
        GTEST_SKIP() << "Wrote " << golden.string();
    }

    auto expected = read_png(golden);
    ASSERT_TRUE(expected.ok()) << expected.error().message
                               << ". Run the tests with DC_UI_UPDATE_GOLDEN=1 to make the golden image.";
    const ImageDiff diff = compare_images(actual, expected.value(), kTolerance);
    const bool pass = diff.same_size && diff.over_fraction <= kMaxFraction;
    if (!pass) {
        // Keep the result and a difference picture next to the test, for the CI artifacts.
        const std::filesystem::path out = std::filesystem::current_path() / "golden-failures";
        std::filesystem::create_directories(out);
        (void)write_png(actual, out / c.file_name());
        if (diff.same_size) {
            (void)write_png(diff_image(actual, expected.value(), kTolerance), out / ("diff_" + c.file_name()));
        }
        ADD_FAILURE() << c.file_name() << ": " << diff.over << " pixels differ (" << diff.over_fraction * 100
                      << "%), largest channel difference " << diff.max_channel_delta
                      << (diff.same_size ? "" : ", and the size is not the same") << ". Output in " << out.string();
    }
}

INSTANTIATE_TEST_SUITE_P(Gallery, Golden, ::testing::ValuesIn(all_cases()), case_name);

}  // namespace
}  // namespace dc::ui

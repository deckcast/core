// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests: each card of the gallery is rendered with the CPU renderer and compared with a stored PNG.
// To make new golden images after an intended change, run the tests with DC_UI_UPDATE_GOLDEN=1 and check the
// new PNG files in tests/golden before you commit them.

#include <deckcast/base/types.hpp>

#include <cctype>
#include <string>

#include <gtest/gtest.h>

#include "gallery.hpp"
#include "golden_compare.hpp"

namespace dc::ui {
namespace {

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

/// Gives all cases: every card in dark Floor and light Dub, and three cards at 200%.
std::vector<GoldenCase> all_cases() {
    std::vector<GoldenCase> cases;
    const Theme dark = Theme::make(Product::floor, Mode::dark);
    const Theme light = Theme::make(Product::dub, Mode::light);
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
    expect_golden(actual, DC_UI_GOLDEN_DIR, c.file_name());
}

INSTANTIATE_TEST_SUITE_P(Gallery, Golden, ::testing::ValuesIn(all_cases()), case_name);

}  // namespace
}  // namespace dc::ui

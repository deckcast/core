// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ui/qr_view.hpp>

#include <memory>
#include <string>

#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Checks that each module is in the picture, black on white, also in a dark theme.
TEST(QrView, DrawsEachModule) {
    Root root(test::floor_dark());
    auto& column = root.set_content(std::make_unique<Stack>(Axis::vertical));
    column.set_align(Align::start);
    auto& view = column.emplace<QrView>(150.0F);
    const std::string text = "http://192.168.1.20:8080/tonight";
    ASSERT_TRUE(view.set_text(text));
    EXPECT_EQ(view.text(), text);
    EXPECT_EQ(view.role(), Role::image);
    root.layout({200, 200});
    SoftwareSurface surface({200, 200});
    root.paint(surface.begin());
    surface.end();
    const Image image = surface.to_image();
    const auto code = QrCode::make(text);
    ASSERT_TRUE(code.ok());
    // 29 modules and a border of 8 make 37, thus one module has 4 pixels, and the code starts at (150 - 116) / 2.
    ASSERT_EQ(code.value().size(), 29U);
    for (usize y = 0; y < 29; ++y) {
        for (usize x = 0; x < 29; ++x) {
            const Color seen = image.at(17 + static_cast<int>(x) * 4 + 2, 17 + static_cast<int>(y) * 4 + 2);
            ASSERT_EQ(seen.r, code.value().dark(x, y) ? 0 : 255) << x << " " << y;
        }
    }
    EXPECT_EQ(image.at(8, 75).r, 255);
}

/// Checks that a text that is not possible leaves no old code.
TEST(QrView, RemovesTheOldCode) {
    QrView view;
    EXPECT_TRUE(view.set_text("a"));
    EXPECT_FALSE(view.set_text(std::string(QrCode::max_text + 1, 'a')));
    EXPECT_TRUE(view.text().empty());
    EXPECT_FALSE(view.set_text(""));
}

}  // namespace
}  // namespace dc::ui

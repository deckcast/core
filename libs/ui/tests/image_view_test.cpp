// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/image_view.hpp>

#include <memory>

#include <deckcast/ui/access.hpp>
#include <deckcast/ui/containers.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/surface.hpp>

#include <gtest/gtest.h>

#include "gallery.hpp"
#include "test_images.hpp"
#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Puts an image view at (10, 10) in a root of 300 × 300, and gives a reference to it.
ImageView& place(Root& root, std::unique_ptr<ImageView> view) {
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal));
    row.set_padding(Insets::all(10)).set_align(Align::start);
    ImageView& ref = row.add(std::move(view));
    root.layout({300, 300});
    return ref;
}

/// Renders a root and gives the pixels.
Image render(Root& root) {
    SoftwareSurface s({300, 300});
    root.paint(s.begin());
    s.end();
    return s.to_image();
}

/// Checks the rectangle of contain: the image keeps its shape and is centered in the box.
TEST(ImageView, ContainRect) {
    const Rect box{0, 0, 160, 160};
    const Rect wide = ImageView::image_rect({200, 100}, box, ImageFit::contain);
    EXPECT_FLOAT_EQ(wide.width, 160);
    EXPECT_FLOAT_EQ(wide.height, 80);
    EXPECT_FLOAT_EQ(wide.y, 40);
    const Rect tall = ImageView::image_rect({50, 100}, box, ImageFit::contain);
    EXPECT_FLOAT_EQ(tall.width, 80);
    EXPECT_FLOAT_EQ(tall.x, 40);
    const Rect same = ImageView::image_rect({500, 500}, box, ImageFit::contain);
    EXPECT_FLOAT_EQ(same.width, 160);
    const ImageArea all = ImageView::source_area({200, 100}, {160, 160}, ImageFit::contain);
    EXPECT_FLOAT_EQ(all.width, 200);
    EXPECT_FLOAT_EQ(all.height, 100);
}

/// Checks the area of cover: the centered part of the image with the shape of the box.
TEST(ImageView, CoverArea) {
    const Rect box{5, 5, 160, 160};
    EXPECT_EQ(ImageView::image_rect({200, 100}, box, ImageFit::cover), box);
    const ImageArea a = ImageView::source_area({200, 100}, {160, 160}, ImageFit::cover);
    EXPECT_FLOAT_EQ(a.x, 50);
    EXPECT_FLOAT_EQ(a.y, 0);
    EXPECT_FLOAT_EQ(a.width, 100);
    EXPECT_FLOAT_EQ(a.height, 100);
    const ImageArea b = ImageView::source_area({100, 300}, {200, 100}, ImageFit::cover);
    EXPECT_FLOAT_EQ(b.width, 100);
    EXPECT_FLOAT_EQ(b.height, 50);
    EXPECT_FLOAT_EQ(b.y, 125);
}

/// Checks the fixed, square and full-width sizes.
TEST(ImageView, Sizes) {
    Root root(test::floor_dark());
    EXPECT_EQ(place(root, std::make_unique<ImageView>(120.0f, 90.0f)).bounds(), (Rect{10, 10, 120, 90}));
    EXPECT_EQ(place(root, std::make_unique<ImageView>(64.0f)).bounds(), (Rect{10, 10, 64, 64}));
    auto& stack = root.set_content(std::make_unique<Stack>(Axis::vertical));
    stack.set_padding(Insets::all(10));
    ImageView& wide = stack.add(std::make_unique<ImageView>(0.0f));
    root.layout({300, 400});
    EXPECT_EQ(wide.bounds().width, 280);
    EXPECT_EQ(wide.bounds().height, 280);
}

/// Checks the role and the names for screen readers, with and without an image.
TEST(ImageView, Accessibility) {
    Root root(test::floor_dark());
    ImageView& v = place(root, std::make_unique<ImageView>());
    EXPECT_EQ(v.role(), Role::image);
    EXPECT_FALSE(v.focusable());
    EXPECT_EQ(v.accessible_name(), "No cover");
    v.set_placeholder(Icon::file, "No picture");
    EXPECT_EQ(v.accessible_name(), "No picture");
    v.set_image(gallery::make_cover(10, 10));
    EXPECT_EQ(v.accessible_name(), "");
    v.set_accessible_name("Cover of Blue Train");
    EXPECT_EQ(v.accessible_name(), "Cover of Blue Train");
    const AccessUpdate u = make_access_tree(root);
    bool found = false;
    for (const AccessNode& n : u.nodes) {
        if (n.id == v.access_id()) {
            found = true;
            EXPECT_EQ(n.role, Role::image);
            EXPECT_EQ(n.name, "Cover of Blue Train");
        }
    }
    EXPECT_TRUE(found);
}

/// Checks that contain paints letterbox bars of the control color, and cover fills the box with the image.
TEST(ImageView, PaintsContainAndCover) {
    Root root(test::floor_dark());
    Image red;
    red.width = 200;
    red.height = 100;
    red.pixels.assign(200 * 100, Color{220, 30, 30, 255});
    ImageView& v = place(root, std::make_unique<ImageView>(160.0f));
    v.set_image(std::move(red));
    const Color control = root.context().theme().colors.control;

    Image out = render(root);
    EXPECT_EQ(out.at(90, 20), control);                    // Top bar.
    EXPECT_EQ(out.at(90, 90), (Color{220, 30, 30, 255}));  // The image.
    EXPECT_EQ(out.at(90, 160), control);                   // Bottom bar.

    v.set_fit(ImageFit::cover);
    out = render(root);
    EXPECT_EQ(out.at(90, 20), (Color{220, 30, 30, 255}));
    EXPECT_EQ(out.at(90, 160), (Color{220, 30, 30, 255}));
    EXPECT_NE(out.at(10, 10), (Color{220, 30, 30, 255}));  // The round corner.

    v.clear_image();
    out = render(root);
    EXPECT_EQ(out.at(20, 90), control);  // The placeholder.
}

}  // namespace
}  // namespace dc::ui

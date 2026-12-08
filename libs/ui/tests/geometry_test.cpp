// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/color.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/path.hpp>

#include <gtest/gtest.h>

namespace dc::ui {
namespace {

/// Checks the edges, the center and the point test of a rectangle.
TEST(Geometry, RectEdgesAndContains) {
    const Rect r{10, 20, 30, 40};
    EXPECT_EQ(r.right(), 40);
    EXPECT_EQ(r.bottom(), 60);
    EXPECT_EQ(r.center(), (Point{25, 40}));
    EXPECT_TRUE(r.contains({10, 20}));
    EXPECT_FALSE(r.contains({40, 30}));  // The right edge is outside.
    EXPECT_FALSE(r.contains({9.9f, 30}));
}

/// Checks that inset does not give a negative size.
TEST(Geometry, InsetClampsToZero) {
    const Rect r{0, 0, 10, 10};
    EXPECT_EQ(r.inset(2), (Rect{2, 2, 6, 6}));
    EXPECT_EQ(r.inset(Insets{1, 2, 3, 4}), (Rect{1, 2, 6, 4}));
    EXPECT_TRUE(r.inset(20).empty());
    EXPECT_EQ(r.inset(-1), (Rect{-1, -1, 12, 12}));
}

/// Checks the intersection of two rectangles.
TEST(Geometry, Intersect) {
    const Rect a{0, 0, 10, 10};
    EXPECT_EQ(a.intersect({5, 5, 10, 10}), (Rect{5, 5, 5, 5}));
    EXPECT_TRUE(a.intersect({20, 20, 5, 5}).empty());
}

/// Checks hex colors, alpha and mixing.
TEST(Color, HexAlphaMix) {
    const Color c = Color::hex(0xFF5A1F);
    EXPECT_EQ(c, (Color{0xFF, 0x5A, 0x1F, 255}));
    EXPECT_EQ(c.with_alpha(0.5f).a, 128);
    EXPECT_EQ(Color::mix(Color::hex(0x000000), Color::hex(0xFFFFFF), 0.5f), (Color{128, 128, 128, 255}));
    EXPECT_EQ(Color::mix(c, Color::hex(0), 0), c);
}

/// Checks the steps and the bounds of rectangle and circle paths.
TEST(Path, RectAndCircle) {
    Path p;
    p.add_rect({0, 0, 20, 10});
    EXPECT_EQ(p.verbs().size(), 5u);
    EXPECT_EQ(p.bounds(), (Rect{0, 0, 20, 10}));

    Path round;
    round.add_rect({0, 0, 20, 10}, 4);
    EXPECT_EQ(round.bounds(), (Rect{0, 0, 20, 10}));

    Path circle;
    circle.add_circle({50, 50}, 10);
    const Rect b = circle.bounds();
    EXPECT_NEAR(b.x, 40, 0.01);
    EXPECT_NEAR(b.width, 20, 0.01);
    EXPECT_EQ(circle.verbs().back(), PathVerb::close);
}

/// Checks that an arc ends at the right angle and that a quadratic curve becomes a cubic curve.
TEST(Path, ArcEndPointAndQuad) {
    Path p;
    p.add_arc({0, 0}, 10, 0, 90);  // From the right to the bottom: y goes down.
    const Point end = p.points().back();
    EXPECT_NEAR(end.x, 0, 1e-4);
    EXPECT_NEAR(end.y, 10, 1e-4);

    Path q;
    q.move_to({0, 0}).quad_to({3, 3}, {6, 0});
    ASSERT_EQ(q.verbs().size(), 2u);
    EXPECT_EQ(q.verbs()[1], PathVerb::cubic);
    EXPECT_NEAR(q.points()[1].x, 2, 1e-5);
    EXPECT_NEAR(q.points()[1].y, 2, 1e-5);
}

}  // namespace
}  // namespace dc::ui

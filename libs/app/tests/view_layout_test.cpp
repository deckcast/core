// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the places of the panels in a view.

#include <deckcast/app/view_layout.hpp>

#include <gtest/gtest.h>

#include <random>
#include <string>

namespace dc::app {
namespace {

/// Gives two columns: "a" above "b" on the left, and "c" on the right.
ViewLayout columns() {
    return {"test", {{"a", {0, 0, 60, 60}}, {"b", {0, 60, 60, 60}}, {"c", {60, 0, 60, 120}}, {"d", {}, false}}};
}

/// Gives the place of a panel.
PanelRect rect(const ViewLayout& layout, const char* panel) {
    return layout.find(panel)->rect;
}

/// Checks that each panel on the screen is in the view and that no two overlap.
void expect_valid(const ViewLayout& layout) {
    for (const PanelPlace& p : layout.places()) {
        if (!p.shown) {
            continue;
        }
        EXPECT_TRUE(p.rect.valid()) << p.panel;
        for (const PanelPlace& q : layout.places()) {
            EXPECT_FALSE(&p != &q && q.shown && p.rect.overlaps(q.rect)) << p.panel << " and " << q.panel;
        }
    }
}

/// Checks that a panel that overlaps an earlier one, or is not in the view, starts hidden.
TEST(ViewLayout, HidesPanelsWithABadPlace) {
    const ViewLayout layout("test", {{"a", {0, 0, 60, 60}}, {"b", {50, 0, 60, 60}}, {"c", {100, 0, 60, 60}}});
    EXPECT_TRUE(layout.shows("a"));
    EXPECT_FALSE(layout.shows("b"));
    EXPECT_FALSE(layout.shows("c"));
    EXPECT_FALSE(layout.shows("none"));
}

/// Checks that a drop on a different panel exchanges the places.
TEST(ViewLayout, DropOnAPanelExchangesThePlaces) {
    ViewLayout layout = columns();
    EXPECT_TRUE(layout.drop("a", 70, 10, 80, 12));
    EXPECT_EQ(rect(layout, "a"), (PanelRect{60, 0, 60, 120}));
    EXPECT_EQ(rect(layout, "c"), (PanelRect{0, 0, 60, 60}));
    expect_valid(layout);
}

/// Checks that a small move in a full layout changes nothing, and does not make the panel smaller.
TEST(ViewLayout, SmallDropInAFullLayoutChangesNothing) {
    ViewLayout layout = columns();
    EXPECT_FALSE(layout.drop("a", 3, 3, 10, 5));
    EXPECT_EQ(layout, columns());
}

/// Checks that a drop on free space moves the panel, and makes it smaller when the space is too small.
TEST(ViewLayout, DropOnFreeSpaceFitsThePanel) {
    ViewLayout layout("test", {{"a", {0, 0, 60, 60}}, {"b", {0, 60, 40, 60}}, {"c", {100, 0, 20, 120}}});
    EXPECT_TRUE(layout.drop("a", 50, 55, 70, 80));
    EXPECT_EQ(rect(layout, "a"), (PanelRect{50, 55, 50, 60}));
    expect_valid(layout);
    EXPECT_FALSE(layout.drop("none", 0, 0, 0, 0));
}

/// Checks that an edge moves all the panels that touch it, and that each keeps the smallest size.
TEST(ViewLayout, EdgeMovesTheNeighbors) {
    ViewLayout layout = columns();
    EXPECT_TRUE(layout.move_edge("a", LayoutAxis::x, true, 20));
    EXPECT_EQ(rect(layout, "a"), (PanelRect{0, 0, 80, 60}));
    EXPECT_EQ(rect(layout, "b"), (PanelRect{0, 60, 80, 60}));
    EXPECT_EQ(rect(layout, "c"), (PanelRect{80, 0, 40, 120}));
    EXPECT_TRUE(layout.move_edge("c", LayoutAxis::x, false, 100));
    EXPECT_EQ(rect(layout, "c").width, kMinPanelUnits);
    EXPECT_FALSE(layout.move_edge("c", LayoutAxis::x, false, 1));
    EXPECT_FALSE(layout.move_edge("c", LayoutAxis::x, true, 10));
    expect_valid(layout);
}

/// Checks that an edge next to free space stops at the next panel.
TEST(ViewLayout, EdgeStopsAtThePanelBehindTheFreeSpace) {
    ViewLayout layout("test", {{"a", {0, 0, 40, 60}}, {"b", {70, 30, 50, 60}}});
    EXPECT_TRUE(layout.move_edge("a", LayoutAxis::x, true, 50));
    EXPECT_EQ(rect(layout, "a").width, 70);
    expect_valid(layout);
}

/// Checks that a panel comes back at its place, in the free space, or on half of the largest panel.
TEST(ViewLayout, ShowFindsAPlace) {
    ViewLayout layout = columns();
    EXPECT_TRUE(layout.hide("b"));
    EXPECT_FALSE(layout.hide("b"));
    EXPECT_TRUE(layout.show("b"));
    EXPECT_EQ(layout, columns());
    EXPECT_TRUE(layout.show("d"));
    EXPECT_EQ(rect(layout, "c"), (PanelRect{60, 0, 60, 60}));
    EXPECT_EQ(rect(layout, "d"), (PanelRect{60, 60, 60, 60}));
    EXPECT_TRUE(layout.hide("a"));
    EXPECT_TRUE(layout.hide("d"));
    EXPECT_TRUE(layout.move_edge("c", LayoutAxis::y, true, 10));
    EXPECT_TRUE(layout.show("d"));
    EXPECT_EQ(rect(layout, "d"), (PanelRect{0, 0, 60, 60}));
    expect_valid(layout);
}

/// Checks that the settings keep the layout, and that a damaged value changes nothing.
TEST(ViewLayout, SavesAndLoads) {
    ViewLayout layout = columns();
    layout.move_edge("a", LayoutAxis::y, true, 15);
    layout.hide("c");
    Settings settings;
    layout.save(settings);
    ViewLayout loaded = columns();
    const auto parsed = Settings::parse(settings.to_json());
    ASSERT_TRUE(parsed.ok());
    EXPECT_TRUE(loaded.load(parsed.value()));
    EXPECT_EQ(loaded, layout);

    for (const char* bad : {"", "1 2 3", "0 0 60 60 more", "0 0 500 60", "-5 0 60 60", "99999999999 0 60 60"}) {
        Settings damaged = settings;
        damaged.set("views.test.a", std::string(bad).empty() ? "x" : bad);
        ViewLayout same = columns();
        EXPECT_FALSE(same.load(damaged)) << bad;
        EXPECT_EQ(same, columns());
    }
    Settings overlap = settings;
    overlap.set("views.test.a", "0 0 120 120");
    ViewLayout same = columns();
    EXPECT_FALSE(same.load(overlap));
    EXPECT_FALSE(same.load(Settings{}));
    EXPECT_EQ(same, columns());
}

/// Checks a file from an older or a newer program: it has a panel that is gone, and does not have a new panel.
TEST(ViewLayout, LoadsAFileWithDifferentPanels) {
    Settings settings;
    settings.set("views.test.old", "0 0 60 60");
    settings.set("views.test.a", "0 0 120 60");
    settings.set("views.test.b", "0 60 60 60");
    ViewLayout layout = columns();
    EXPECT_TRUE(layout.load(settings));
    EXPECT_EQ(rect(layout, "a").width, 120);
    EXPECT_TRUE(layout.shows("c"));   // New, and on the screen in the default layout.
    EXPECT_FALSE(layout.shows("d"));  // New, and hidden in the default layout.
    EXPECT_EQ(layout.find("old"), nullptr);
    expect_valid(layout);
}

/// Checks with many random changes that the panels never overlap and never leave the view.
TEST(ViewLayout, StaysValidWithRandomChanges) {
    std::mt19937 random(7);
    const auto pick = [&random](int from, int to) { return std::uniform_int_distribution(from, to)(random); };
    std::vector<PanelPlace> places;
    for (int i = 0; i < 12; ++i) {
        places.push_back({"p" + std::to_string(i), {(i % 4) * 30, (i / 4) * 40, 30, 40}});
    }
    ViewLayout layout("test", places);
    for (int i = 0; i < 20000; ++i) {
        const std::string panel = "p" + std::to_string(pick(0, 11));
        switch (pick(0, 5)) {
            case 0: layout.hide(panel); break;
            case 1: layout.show(panel); break;
            case 2: layout.drop(panel, pick(-20, 130), pick(-20, 130), pick(-5, 125), pick(-5, 125)); break;
            default:
                layout.move_edge(panel, pick(0, 1) == 0 ? LayoutAxis::x : LayoutAxis::y, pick(0, 1) == 0,
                                 pick(-40, 40));
        }
        expect_valid(layout);
        ASSERT_FALSE(HasFailure()) << "change " << i;
    }
}

}  // namespace
}  // namespace dc::app

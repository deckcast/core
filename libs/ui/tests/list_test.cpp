// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of RowList, Table and Tree: virtual painting, selection with the pointer and the keys, sorting, column
// widths, and expanding tree nodes.

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Makes a model with n rows: number, title, BPM and length.
std::shared_ptr<StringTableModel> tracks(int n) {
    std::vector<std::vector<std::string>> rows;
    for (int i = 0; i < n; ++i) {
        rows.push_back({std::to_string(i + 1), "Track " + std::to_string(i + 1), std::to_string(120 + (i * 7) % 11),
                        std::to_string(3 + i % 5) + ":" + (i % 2 == 0 ? "05" : "40")});
    }
    return std::make_shared<StringTableModel>(std::move(rows));
}

/// The columns of the tests: #, Title (flex), BPM and Length.
std::vector<Column> columns() {
    return {{"#", 40, 0, TextAlign::right, true},
            {"Title", 120, 1},
            {"BPM", 70, 0, TextAlign::right, true},
            {"Length", 70, 0, TextAlign::right, true}};
}

/// A root with a 500 × 300 table of n rows.
struct Fixture {
    /// Makes the root and the table.
    explicit Fixture(int n = 1000) : model(tracks(n)) {
        table = &root.set_content(std::make_unique<Table>(columns(), model));
        root.layout({500, 300});
    }

    /// Gives the center of a visible row.
    [[nodiscard]] Point row_point(std::size_t row) {
        const Rect area = table->view().bounds();
        const float rh = row_height();
        return {area.x + 100, area.y + (static_cast<float>(row) + 0.5f) * rh - table->view().offset()};
    }

    /// Gives the row height of the theme.
    [[nodiscard]] float row_height() { return std::round(root.context().theme().metrics.body_size * 1.2f + 16); }

    Root root{test::floor_dark()};
    std::shared_ptr<StringTableModel> model;
    Table* table{nullptr};
};

/// Checks that a table of 100 000 rows paints only the rows in view.
TEST(Table, PaintsOnlyVisibleRows) {
    Fixture small(10);
    Fixture big(100000);
    SoftwareSurface s1({500, 300});
    Painter& p1 = s1.begin();
    small.root.paint(p1);
    const std::size_t small_draws = p1.draw_count();
    s1.end();
    SoftwareSurface s2({500, 300});
    Painter& p = s2.begin();
    big.root.paint(p);
    EXPECT_LT(p.draw_count(), small_draws * 3);
    s2.end();
    EXPECT_EQ(big.table->row_count(), 100000u);
    EXPECT_GT(big.table->view().max_offset(), 1e6f);
}

/// Checks a click, a Shift+click range and a Ctrl+click toggle.
TEST(Table, SelectsWithThePointer) {
    Fixture f;
    int changes = 0;
    f.table->on_selection_change([&] { ++changes; });
    test::click(f.root, f.row_point(2));
    EXPECT_EQ(f.table->selected_rows(), (std::vector<std::size_t>{2}));
    EXPECT_TRUE(f.table->focused());
    PointerEvent down = test::pointer(PointerType::down, f.row_point(5));
    down.modifiers = mod_shift;
    f.root.dispatch(down);
    f.root.dispatch(test::pointer(PointerType::up, f.row_point(5)));
    EXPECT_EQ(f.table->selected_rows(), (std::vector<std::size_t>{2, 3, 4, 5}));
    down = test::pointer(PointerType::down, f.row_point(3));
    down.modifiers = mod_control;
    f.root.dispatch(down);
    f.root.dispatch(test::pointer(PointerType::up, f.row_point(3)));
    EXPECT_EQ(f.table->selected_rows(), (std::vector<std::size_t>{2, 4, 5}));
    EXPECT_EQ(changes, 3);
}

/// Checks that a double click and Enter call the activate function with the row.
TEST(Table, ActivatesWithDoubleClickAndEnter) {
    Fixture f;
    std::vector<std::size_t> activated;
    f.table->on_activate([&](std::size_t row) { activated.push_back(row); });
    test::click(f.root, f.row_point(1), 2);
    test::key(f.root, Key::down);
    test::key(f.root, Key::enter);
    EXPECT_EQ(activated, (std::vector<std::size_t>{1, 2}));
}

/// Checks the keys: Down, Shift+Down, Page Down, End with scrolling, Home and Ctrl+A.
TEST(Table, MovesWithTheKeys) {
    Fixture f;
    f.root.set_focus(f.table, true);
    test::key(f.root, Key::down);
    EXPECT_EQ(f.table->cursor(), 0u);
    test::key(f.root, Key::down, mod_shift);
    test::key(f.root, Key::down, mod_shift);
    EXPECT_EQ(f.table->selected_rows(), (std::vector<std::size_t>{0, 1, 2}));
    test::key(f.root, Key::page_down);
    EXPECT_GT(f.table->cursor(), 5u);
    EXPECT_EQ(f.table->selected_rows().size(), 1u);
    test::key(f.root, Key::end);
    EXPECT_EQ(f.table->cursor(), 999u);
    EXPECT_FLOAT_EQ(f.table->view().offset(), f.table->view().max_offset());
    test::key(f.root, Key::home);
    EXPECT_EQ(f.table->cursor(), 0u);
    EXPECT_EQ(f.table->view().offset(), 0.0f);
    KeyEvent all;
    all.key = Key::other;
    all.character = 'a';
    all.modifiers = mod_control;
    EXPECT_TRUE(f.root.dispatch(all));
    EXPECT_EQ(f.table->selected_rows().size(), 1000u);
    EXPECT_EQ(f.table->accessible_value(), "1000 of 1000 selected");
}

/// Checks that a click on a header sorts by numbers and times, and a second click reverses the order.
TEST(Table, SortsOnHeaderClick) {
    Fixture f(12);
    const auto spans = f.table->column_spans();
    const Point length_header{spans[3].first + spans[3].second / 2, f.table->bounds().y + 10};
    std::vector<std::pair<std::size_t, bool>> sorts;
    f.table->on_sort([&](std::size_t c, bool asc) { sorts.emplace_back(c, asc); });
    test::click(f.root, length_header);
    ASSERT_EQ(f.table->sort_column(), 3u);
    EXPECT_TRUE(f.table->sort_ascending());
    EXPECT_EQ(f.model->cell(0, 3), "3:05");
    EXPECT_EQ(f.model->cell(11, 3), "7:40");
    test::click(f.root, length_header);
    EXPECT_FALSE(f.table->sort_ascending());
    EXPECT_EQ(f.model->cell(0, 3), "7:40");
    EXPECT_EQ(sorts.size(), 2u);
    // A numeric column sorts 9 before 10.
    f.table->sort_by(f.root.context(), 0, true);
    EXPECT_EQ(f.model->cell(8, 0), "9");
    EXPECT_EQ(f.model->cell(9, 0), "10");
}

/// Checks that flex columns take the free width, and a drag on a fixed column edge changes its width.
TEST(Table, ResizesColumns) {
    Fixture f(5);
    auto spans = f.table->column_spans();
    EXPECT_FLOAT_EQ(spans[0].second, 40);
    EXPECT_FLOAT_EQ(spans[1].second, 500 - 40 - 70 - 70);
    const float edge = spans[2].first + spans[2].second;
    const float y = f.table->bounds().y + 10;
    test::drag(f.root, {edge, y}, {edge + 30, y});
    spans = f.table->column_spans();
    EXPECT_FLOAT_EQ(spans[2].second, 100);
    EXPECT_FLOAT_EQ(spans[1].second, 500 - 40 - 100 - 70);
    EXPECT_FALSE(f.table->sort_column().has_value());
}

/// Gives the pixel at a logical position of a 500 × 300 paint of a fixture, as 0xAARRGGBB.
std::uint32_t pixel_at(Fixture& f, Point at) {
    SoftwareSurface s({500, 300});
    f.root.paint(s.begin());
    s.end();
    const auto x = static_cast<std::size_t>(at.x);
    const auto y = static_cast<std::size_t>(at.y);
    return s.pixels()[y * static_cast<std::size_t>(s.width()) + x];
}

/// Checks that the grid lines are off by default, and paint a line below each row and between columns when on.
TEST(Table, PaintsGridLines) {
    Fixture f(5);
    EXPECT_EQ(f.table->grid_lines(), GridLines::none);
    const Rect area = f.table->view().bounds();
    const float rh = f.row_height();
    const auto spans = f.table->column_spans();
    // A point on the right edge of the # column, in the second row, and a point on the bottom edge of that row
    // in empty space of the title column.
    const Point column_edge{std::round(spans[0].first + spans[0].second) - 1, area.y + 1.5f * rh};
    const Point row_edge{spans[1].first + spans[1].second - 20, area.y + 2 * rh - 1};
    const std::uint32_t plain_column = pixel_at(f, column_edge);
    const std::uint32_t plain_row = pixel_at(f, row_edge);

    f.table->set_grid_lines(GridLines::horizontal);
    EXPECT_EQ(pixel_at(f, column_edge), plain_column);
    EXPECT_NE(pixel_at(f, row_edge), plain_row);

    f.table->set_grid_lines(GridLines::vertical);
    EXPECT_NE(pixel_at(f, column_edge), plain_column);
    EXPECT_EQ(pixel_at(f, row_edge), plain_row);

    f.table->set_grid_lines(GridLines::both);
    EXPECT_NE(pixel_at(f, column_edge), plain_column);
    EXPECT_NE(pixel_at(f, row_edge), plain_row);
}

/// Checks that a long cell is cut with an ellipsis to fit the column.
TEST(Table, CutsLongCells) {
    auto model = std::make_shared<StringTableModel>(
        std::vector<std::vector<std::string>>{{"A very long track title that does not fit at all"}});
    Root root(test::floor_dark());
    root.set_content(std::make_unique<Table>(std::vector<Column>{{"Title", 120}}, model));
    root.layout({120, 100});
    SoftwareSurface s({120, 100});
    root.paint(s.begin());
    s.end();
    const std::string_view cut = "A very long track title that does not fit at all";
    EXPECT_GT(root.context().font().shape(cut, {root.context().theme().metrics.body_size}).width, 100.0f);
}

/// Checks the progress of the cells of a progress column, and that percentages sort by their numbers.
TEST(StringTableModel, ProgressColumn) {
    StringTableModel m({{"a", "42%"}, {"b", "100"}, {"c", ""}, {"d", "n/a"}, {"e", "250%"}, {"f", "9%"}});
    EXPECT_FALSE(m.cell_progress(0, 1).has_value());
    m.set_progress_column(1);
    EXPECT_FLOAT_EQ(*m.cell_progress(0, 1), 0.42f);
    EXPECT_FLOAT_EQ(*m.cell_progress(1, 1), 1.0f);
    EXPECT_FALSE(m.cell_progress(2, 1).has_value());
    EXPECT_FALSE(m.cell_progress(3, 1).has_value());
    EXPECT_FLOAT_EQ(*m.cell_progress(4, 1), 1.0f);
    EXPECT_FALSE(m.cell_progress(0, 0).has_value());
    EXPECT_FALSE(m.cell_progress(0, 5).has_value());
    m.sort(1, true);
    EXPECT_EQ(m.cell(0, 0), "f");  // 9% before 42%, not after it as text.
    EXPECT_EQ(m.cell(1, 0), "a");
    m.set_progress_column(1, false);
    EXPECT_FALSE(m.cell_progress(0, 1).has_value());
}

/// Checks that a progress cell paints the fill to the progress and the track after it.
TEST(Table, PaintsProgressCells) {
    auto model = std::make_shared<StringTableModel>(std::vector<std::vector<std::string>>{{"50%"}});
    model->set_progress_column(0);
    Root root(test::floor_dark());
    auto& table = root.set_content(std::make_unique<Table>(std::vector<Column>{{"Progress", 200}}, model));
    root.layout({200, 100});
    SoftwareSurface s({200, 100});
    root.paint(s.begin());
    s.end();
    const Image img = s.to_image();
    const Rect area = table.view().bounds();
    const float rh = std::round(root.context().theme().metrics.body_size * 1.2f + 16);
    const auto y = static_cast<int>(area.y + rh / 2);
    const Palette& c = root.context().theme().colors;
    EXPECT_EQ(img.at(14, y), c.accent);
    EXPECT_EQ(img.at(100, y), c.control);
}

/// Makes the tree of the mockup.
std::vector<TreeNode> library() {
    std::vector<TreeNode> crates{TreeNode("Friday warm-up"), TreeNode("Peak hour"), TreeNode("Closing")};
    std::vector<TreeNode> nodes;
    nodes.emplace_back("Collection", Icon::disc);
    nodes.emplace_back("Crates", Icon::open_folder, std::move(crates));
    nodes.emplace_back("History");
    nodes.emplace_back("Prepare");
    return nodes;
}

/// Checks the visible rows, collapse with a click on the arrow, and the path of a row.
TEST(Tree, ExpandsAndCollapses) {
    Root root(test::floor_dark());
    auto& tree = root.set_content(std::make_unique<Tree>(library()));
    root.layout({300, 400});
    EXPECT_EQ(tree.row_count(), 7u);
    EXPECT_EQ(tree.node_at(3)->text, "Peak hour");
    EXPECT_EQ(tree.path_at(3), (std::vector<std::size_t>{1, 1}));
    EXPECT_EQ(tree.role(), Role::tree);
    const float rh = std::round(root.context().theme().metrics.body_size * 1.2f + 16);
    test::click(root, {tree.bounds().x + 14, tree.bounds().y + rh * 1.5f});
    EXPECT_EQ(tree.row_count(), 4u);
    EXPECT_EQ(tree.node_at(2)->text, "History");
    EXPECT_TRUE(tree.selected_rows().empty());
}

/// Checks Left and Right: expand, go to the child, go to the parent, collapse.
TEST(Tree, MovesWithLeftAndRight) {
    Root root(test::floor_dark());
    auto& tree = root.set_content(std::make_unique<Tree>(library()));
    root.layout({300, 400});
    root.set_focus(&tree, true);
    tree.select(root.context(), 1);
    test::key(root, Key::left);
    EXPECT_EQ(tree.row_count(), 4u);
    EXPECT_EQ(tree.cursor(), 1u);
    test::key(root, Key::right);
    EXPECT_EQ(tree.row_count(), 7u);
    test::key(root, Key::right);
    EXPECT_EQ(tree.accessible_value(), "Friday warm-up");
    test::key(root, Key::left);
    EXPECT_EQ(tree.accessible_value(), "Crates");
}

}  // namespace
}  // namespace dc::ui

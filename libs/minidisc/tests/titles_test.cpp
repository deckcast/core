// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/titles.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// A disc title without "//" is only a title.
TEST(Titles, PlainTitleHasNoGroups) {
    auto parsed = parse_disc_title("Greatest Hits");
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value().title, "Greatest Hits");
    EXPECT_TRUE(parsed.value().groups.empty());
    EXPECT_EQ(format_disc_title(parsed.value()), "Greatest Hits");
}

/// The group text of the clean-room example gives the title and two groups.
TEST(Titles, GroupTextRoundTrip) {
    const std::string text = "0;GroovyMix//1-5;Thumpen//6-8;Bumpen//9;Single//";
    auto parsed = parse_disc_title(text);
    ASSERT_TRUE(parsed.ok());
    const DiscTitle& title = parsed.value();
    EXPECT_EQ(title.title, "GroovyMix");
    ASSERT_EQ(title.groups.size(), 3U);
    EXPECT_EQ(title.groups[0].first, 1);
    EXPECT_EQ(title.groups[0].last, 5);
    EXPECT_EQ(title.groups[0].name, "Thumpen");
    EXPECT_EQ(title.groups[2].first, 9);
    EXPECT_EQ(title.groups[2].last, 9);
    EXPECT_EQ(format_disc_title(title), text);
}

/// A broken range in the group text is a parse failure.
TEST(Titles, BadGroupFails) {
    EXPECT_FALSE(parse_disc_title("0;X//5-2;Back//").ok());
    EXPECT_FALSE(parse_disc_title("0;X//a-b;Name//").ok());
    EXPECT_FALSE(parse_disc_title("0;X//3 Name//").ok());
}

/// Groups must not overlap and must be in the tracks of the disc.
TEST(Titles, ValidateGroups) {
    std::vector<Group> groups{{1, 3, "A"}, {4, 5, "B"}};
    EXPECT_TRUE(validate_groups(groups, 5).ok());
    EXPECT_FALSE(validate_groups(groups, 4).ok());
    groups.push_back({3, 3, "C"});
    EXPECT_FALSE(validate_groups(groups, 5).ok());
    std::vector<Group> slash{{1, 1, "a//b"}};
    EXPECT_FALSE(validate_groups(slash, 1).ok());
}

/// Accents, quotes and dashes become ASCII. Other characters become "?".
TEST(Titles, HalfWidthFolds) {
    EXPECT_EQ(half_width("Beyonc\xC3\xA9"), "Beyonce");
    EXPECT_EQ(half_width("Motörhead"), "Motorhead");
    EXPECT_EQ(half_width("\xE2\x80\x9CHi\xE2\x80\x9D \xE2\x80\x93 there\xE2\x80\xA6"), "\"Hi\" - there.");
    EXPECT_EQ(half_width("\xC5\x81\xC3\xB3"
                         "d\xC5\xBA"),
              "Lodz");
    EXPECT_EQ(half_width("\xE6\x97\xA5\xE6\x9C\xAC"), "??");
    EXPECT_EQ(half_width("tab\there"), "tabhere");
    EXPECT_EQ(half_width("bad\xFF"), "bad?");
    EXPECT_EQ(half_width("cut\xC3"), "cut?");
    EXPECT_TRUE(is_half_width(half_width("Bj\xC3\xB6rk \xE2\x80\x94 Vespertine")));
}

/// A title uses one cell for each 7 characters.
TEST(Titles, CellBudget) {
    EXPECT_EQ(title_cells(0), 0);
    EXPECT_EQ(title_cells(1), 1);
    EXPECT_EQ(title_cells(7), 1);
    EXPECT_EQ(title_cells(8), 2);
    std::vector<std::string> titles(254, "1234567");
    TitleBudget budget = title_budget("Disc", titles);
    EXPECT_EQ(budget.cells_used, 255);
    EXPECT_TRUE(budget.fits);
    titles.push_back("x");
    budget = title_budget("Disc", titles);
    EXPECT_FALSE(budget.fits);
    EXPECT_EQ(budget.cells_free, -1);
}

}  // namespace
}  // namespace dc::minidisc

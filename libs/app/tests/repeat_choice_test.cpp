// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/app/repeat_choice.hpp>
#include <deckcast/base/civil.hpp>
#include <deckcast/base/repeat_rule.hpp>

#include <gtest/gtest.h>

namespace {

using namespace dc::app;

/// Friday 2026-12-25, the fourth Friday of the month.
constexpr dc::s64 friday = dc::civil::day_of_civil(2026, 12, 25);

/// Checks that each rule is valid and has its own name.
TEST(RepeatChoice, NamesEachRule) {
    for (int i = 0; i <= static_cast<int>(Repeat::monthly_weekday); ++i) {
        const auto repeat = static_cast<Repeat>(i);
        const std::string rule = rule_text(repeat, friday);
        EXPECT_EQ(rule.empty(), repeat == Repeat::once);
        EXPECT_TRUE(rule.empty() || dc::parse_repeat_rule(rule).ok()) << rule;
        EXPECT_EQ(repeat_name(rule, friday), name_of(repeat));
    }
    EXPECT_EQ(repeat_name("FREQ=YEARLY", friday), "Special rule: FREQ=YEARLY");
}

/// Checks that the field gives the present rule, for a new day too.
TEST(RepeatChoice, KeepsTheRule) {
    Form form;
    const RepeatField monthly(form, {Repeat::weekly, Repeat::monthly_weekday},
                              rule_text(Repeat::monthly_weekday, friday), friday);
    EXPECT_EQ(monthly.rule(friday), "FREQ=MONTHLY;BYDAY=4FR");
    EXPECT_EQ(monthly.rule(friday - 7), "FREQ=MONTHLY;BYDAY=3FR");

    const RepeatField special(form, {Repeat::once, Repeat::weekly}, "FREQ=YEARLY", friday);
    EXPECT_EQ(special.rule(friday), "FREQ=YEARLY");
}

}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/script_text.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Writes and reads each kind of link.
TEST(DvdScriptText, WritesAndReadsLinks) {
    const std::vector<std::pair<Link, std::string>> cases{
        {{LinkKind::menu, 4, 0, 0}, "menu 4"},
        {{LinkKind::menu, 4, 2, 0}, "menu 4 page 3"},
        {{LinkKind::title, 7, 0, 0}, "title 7"},
        {{LinkKind::chapter, 7, 0, 9}, "chapter 7 9"},
        {{LinkKind::playlist, 8, 0, 0}, "playlist 8"},
        {{LinkKind::script, 12, 0, 0}, "script 12"},
        {{LinkKind::parent_menu, 0, 0, 0}, "parent"},
        {{LinkKind::calling_menu, 0, 0, 0}, "calling-menu"},
        {{LinkKind::previous_page, 0, 0, 0}, "previous-page"},
        {{LinkKind::next_page, 0, 0, 0}, "next-page"},
        {{LinkKind::loop, 0, 0, 0}, "loop"},
        {{LinkKind::stop, 0, 0, 0}, "stop"},
    };
    for (const auto& [link, text] : cases) {
        EXPECT_EQ(link_to_text(link), text);
        auto back = link_from_text(text);
        ASSERT_TRUE(back.ok()) << text << ": " << back.error().message;
        EXPECT_EQ(back.value(), link) << text;
    }
    for (const char* bad : {"", "menu", "menu 0", "menu 4 page 0", "menu 4 side 2", "chapter 7", "title x", "stop now",
                            "jump 4", "title 4 5"}) {
        EXPECT_FALSE(link_from_text(bad).ok()) << bad;
    }
}

/// Reads each command, leaves out comments and empty lines, and writes the same text back.
TEST(DvdScriptText, RoundTripsScripts) {
    const std::string text =
        "# Pick a song\n"
        "r0 = 3\n"
        "\n"
        "r1 += r0   # add\n"
        "r1 -= 1\n"
        "r1 *= 2\n"
        "r1 /= 2\n"
        "r1 %= 5\n"
        "r1 &= 255\n"
        "r1 |= 256\n"
        "r1 ^= 1\n"
        "r2 = random 6\n"
        "r3 = s8\n"
        "if r2 == 1 go title 7\n"
        "if r2 >= r0 go menu 4 page 2\n"
        "if s7 & 3 go script 12\n"
        "go stop\n";
    auto commands = parse_script(text);
    ASSERT_TRUE(commands.ok()) << commands.error().message;
    ASSERT_EQ(commands.value().size(), 15U);
    const auto& first = std::get<AssignCommand>(commands.value()[0]);
    EXPECT_EQ(first, (AssignCommand{0, AssignOp::set, {OperandKind::value, 3}}));
    EXPECT_EQ(std::get<AssignCommand>(commands.value()[1]).value, (Operand{OperandKind::reg, 0}));
    EXPECT_EQ(std::get<AssignCommand>(commands.value()[9]).op, AssignOp::random);
    EXPECT_EQ(std::get<AssignCommand>(commands.value()[10]).value, (Operand{OperandKind::system, 8}));
    const auto& jump = std::get<JumpCommand>(commands.value()[12]);
    ASSERT_TRUE(jump.when.has_value());
    EXPECT_EQ(jump.when->compare, CompareOp::greater_eq);
    EXPECT_EQ(jump.link, (Link{LinkKind::menu, 4, 1, 0}));
    EXPECT_FALSE(std::get<JumpCommand>(commands.value()[14]).when.has_value());

    Script script{1, "Pick", commands.value()};
    auto again = parse_script(script_to_text(script));
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value(), commands.value());
    EXPECT_EQ(command_to_text(commands.value()[13]), "if s7 & 3 go script 12");
}

/// Gives the number of the first bad line.
TEST(DvdScriptText, ReportsBadLines) {
    /// Gives the message of a parse that must fail.
    auto message = [](std::string_view text) {
        auto r = parse_script(text);
        return r.ok() ? std::string("(no error)") : r.error().message;
    };
    EXPECT_NE(message("r0 = 1\nr0 == 2\n").find("Line 2"), std::string::npos);
    EXPECT_NE(message("jump 4").find("not a command"), std::string::npos);
    EXPECT_NE(message("r0 = 70000").find("not a number"), std::string::npos);
    EXPECT_NE(message("r0 = x").find("not a number"), std::string::npos);
    EXPECT_NE(message("if 3 == r0 go stop").find("not a register"), std::string::npos);
    EXPECT_NE(message("if r0 =< 3 go stop").find("compare"), std::string::npos);
    EXPECT_NE(message("if r0 == 3 stop").find("condition"), std::string::npos);
    EXPECT_NE(message("go").find("missing"), std::string::npos);
    EXPECT_NE(message("r0 = random 6 7").find("assignment"), std::string::npos);
    EXPECT_NE(message("r0 = random").find("not a number"), std::string::npos);
    EXPECT_TRUE(parse_script("").ok());
    EXPECT_TRUE(parse_script("# only a comment\n\n").value().empty());
}

}  // namespace
}  // namespace dc::dvd

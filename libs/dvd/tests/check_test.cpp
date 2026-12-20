// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/check.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace dc::dvd {
namespace {

/// Tells if an issue of a severity has a text in its message.
bool has(const std::vector<Issue>& issues, Severity severity, const std::string& text) {
    return std::any_of(issues.begin(), issues.end(), [&](const Issue& i) {
        /// Compares one issue.
        return i.severity == severity && i.message.find(text) != std::string::npos;
    });
}

/// Adds a button to the first page of the main menu and gives its id.
u64 add_button(Project& p, Rect rect, Link link, std::string label = "Play") {
    MenuItem item;
    item.id = p.new_id();
    item.rect = rect;
    item.content = ButtonItem{std::move(label), {}, {}, link, {}};
    p.menus[0].pages[0].items.push_back(item);
    return item.id;
}

/// A good project has no issue.
TEST(DvdCheck, PassesAGoodProject) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 title = add_video_title(p, "Film", "film.mp4");
    add_button(p, {0.3, 0.6, 0.7, 0.7}, {LinkKind::title, title, 0, 0});
    const auto issues = check_project(p);
    EXPECT_TRUE(issues.empty()) << issues.front().message;
    EXPECT_FALSE(has_errors(issues));
}

/// Finds too many buttons: 36 fit on a 4:3 page and 18 on a widescreen page.
TEST(DvdCheck, CountsButtons) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::widescreen);
    for (int i = 0; i < 19; ++i) {
        const double x = 0.1 + 0.04 * i;
        add_button(p, {x, 0.5, x + 0.03, 0.55}, {LinkKind::stop, 0, 0, 0});
    }
    EXPECT_TRUE(has(check_project(p), Severity::error, "has 19 buttons; at most 18 fit on a widescreen page"));
    p.aspect = Aspect::standard;
    EXPECT_FALSE(has_errors(check_project(p)));
    EXPECT_EQ(max_buttons(Aspect::standard), 36U);
}

/// Warns about text outside the title safe area and buttons outside the action safe area, and finds items outside
/// the frame.
TEST(DvdCheck, ChecksSafeAreas) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    p.menus[0].pages[0].items[0].rect = {0.02, 0.17, 0.9, 0.3};
    add_button(p, {0.01, 0.5, 0.2, 0.6}, {LinkKind::stop, 0, 0, 0}, "Edge");
    add_button(p, {0.3, 0.5, 1.2, 0.6}, {LinkKind::stop, 0, 0, 0}, "Out");
    const auto issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::warning, "the text \"Disc\" is outside the title safe area"));
    EXPECT_TRUE(has(issues, Severity::warning, "the button \"Edge\" is outside the action safe area"));
    EXPECT_TRUE(has(issues, Severity::error, "an item is not inside the frame"));
}

/// Finds chapters less than 1 s apart, chapters outside a slideshow, and empty titles.
TEST(DvdCheck, ChecksChaptersAndTitles) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 film = add_video_title(p, "Film", "film.mp4");
    add_chapter(p, film, kTicksPerSecond / 2);
    const u64 show = add_slideshow(p, "Show", {"a.jpg", "b.jpg"});
    add_chapter(p, show, 20 * kTicksPerSecond);
    Title empty;
    empty.id = p.new_id();
    empty.name = "Empty";
    p.titles.push_back(empty);
    const auto issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::error, "chapter 2 is 0.50 s after chapter 1"));
    EXPECT_TRUE(has(issues, Severity::error, "The title \"Show\": chapter 3 is outside the title"));
    EXPECT_TRUE(has(issues, Severity::error, "The title \"Empty\" has no video and no picture"));
}

/// Finds broken links, bad neighbours, page links at the ends, bad colour sets and unknown playlist titles.
TEST(DvdCheck, ChecksLinksAndMenus) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    add_button(p, {0.3, 0.5, 0.5, 0.6}, {LinkKind::title, 777, 0, 0}, "Lost");
    const u64 back = add_button(p, {0.3, 0.6, 0.5, 0.7}, {LinkKind::previous_page, 0, 0, 0}, "Back");
    std::get<ButtonItem>(p.menus[0].pages[0].items.back().content).neighbours = {back, 4242, 0, 0};
    p.menus[0].colors.inactive = 7;
    p.playlists.push_back({p.new_id(), "List", {888}, {}});
    p.first_play = {LinkKind::menu, p.menus[0].id, 3, 0};
    const auto issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::error, "The first play links to a part that is not in the project"));
    EXPECT_TRUE(has(issues, Severity::error, "the button \"Lost\" links to a part that is not in the project"));
    EXPECT_TRUE(has(issues, Severity::warning, "goes to the page before the first page"));
    EXPECT_TRUE(has(issues, Severity::error, "has a neighbour that is not a button of the page"));
    EXPECT_TRUE(has(issues, Severity::error, "uses a colour set that is not 1 to 4"));
    EXPECT_TRUE(has(issues, Severity::error, "The playlist \"List\" has a title that is not in the project"));
}

/// Finds a project without parts, ids that are used twice, and too many titles.
TEST(DvdCheck, ChecksTheProject) {
    Project empty;
    EXPECT_TRUE(has(check_project(empty), Severity::error, "has no menu and no title"));
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    for (int i = 0; i < 100; ++i) {
        add_video_title(p, "T", "t.mp4");
    }
    p.titles[1].id = p.titles[0].id;
    const auto issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::error, "has 100 titles and playlists; a disc holds at most 99"));
    EXPECT_TRUE(has(issues, Severity::error, "is not unique"));
}

/// Finds bad registers, divisions by 0, page links, missing scripts, long scripts and scripts that call themselves.
TEST(DvdCheck, ChecksScripts) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 title = add_video_title(p, "Film", "film.mp4");
    const u64 good = add_script(p, "Good");
    p.find_script(good)->commands = {
        AssignCommand{13, AssignOp::random, {OperandKind::value, 4}},
        JumpCommand{{LinkKind::title, title, 0, 0},
                    Condition{{OperandKind::system, 23}, CompareOp::less, {OperandKind::reg, 13}}},
    };
    p.menus[0].start_script = good;
    add_button(p, {0.3, 0.6, 0.7, 0.7}, {LinkKind::script, good, 0, 0});
    auto issues = check_project(p);
    EXPECT_TRUE(issues.empty()) << issues.front().message;

    const u64 bad = add_script(p, "Bad");
    p.find_script(bad)->commands = {
        AssignCommand{14, AssignOp::set, {OperandKind::value, 1}},
        AssignCommand{0, AssignOp::divide, {OperandKind::value, 0}},
        AssignCommand{0, AssignOp::set, {OperandKind::system, 24}},
        JumpCommand{{LinkKind::next_page, 0, 0, 0}, std::nullopt},
        JumpCommand{{LinkKind::title, 999, 0, 0}, std::nullopt},
        JumpCommand{{LinkKind::stop, 0, 0, 0}, Condition{{OperandKind::value, 1}, CompareOp::equal, {}}},
        JumpCommand{{LinkKind::script, bad, 0, 0}, std::nullopt},
    };
    p.menus[0].end_action = {LinkKind::script, 998, 0, 0};
    issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::error, "line 1 uses r14"));
    EXPECT_TRUE(has(issues, Severity::error, "line 2 divides by 0"));
    EXPECT_TRUE(has(issues, Severity::error, "line 3 reads s24"));
    EXPECT_TRUE(has(issues, Severity::error, "line 4 goes to a page"));
    EXPECT_TRUE(has(issues, Severity::error, "line 5 links to a part that is not in the project"));
    EXPECT_TRUE(has(issues, Severity::error, "line 6 compares a number"));
    EXPECT_TRUE(has(issues, Severity::warning, "line 7 runs its own script again"));
    EXPECT_TRUE(has(issues, Severity::error, "The end action of The menu"));

    p.find_script(bad)->commands.assign(kMaxScriptCommands + 1, AssignCommand{});
    p.menus[0].start_script = 997;
    issues = check_project(p);
    EXPECT_TRUE(has(issues, Severity::error, "commands; a script holds at most"));
    EXPECT_TRUE(has(issues, Severity::error, "The start script of"));
}

}  // namespace
}  // namespace dc::dvd

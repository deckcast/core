// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/navigation.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Makes a button item with a place and a link.
MenuItem button(u64 id, Rect rect, Link link = {}) {
    return MenuItem{id, rect, ButtonItem{"", {}, "", link, {}}};
}

/// Makes a page with a text item and four buttons in a square: 1 top left, 2 top right, 3 bottom left and 4 bottom
/// right.
MenuPage square_page() {
    MenuPage page;
    page.items.push_back(MenuItem{9, {0.1, 0.05, 0.9, 0.15}, TextItem{"Menu", {}, true}});
    page.items.push_back(button(1, {0.1, 0.3, 0.3, 0.4}));
    page.items.push_back(button(2, {0.6, 0.3, 0.8, 0.4}));
    page.items.push_back(button(3, {0.1, 0.6, 0.3, 0.7}));
    page.items.push_back(button(4, {0.6, 0.6, 0.8, 0.7}));
    return page;
}

/// Moves the time on by the activated time, so that the link of a pressed button runs.
void finish_activation(Player& player) {
    player.advance(kActivatedTime, 0);
}

/// Gives the buttons in z-order and leaves out text and pictures.
TEST(DvdNavigation, ListsTheButtonsOfAPage) {
    EXPECT_EQ(page_buttons(square_page()), (std::vector<u64>{1, 2, 3, 4}));
    EXPECT_TRUE(page_buttons(MenuPage{}).empty());
}

/// Moves to the nearest button in each direction, and gives 0 when no button lies there.
TEST(DvdNavigation, MovesToTheNearestButton) {
    const auto page = square_page();
    EXPECT_EQ(next_button(page, 1, Direction::right), 2U);
    EXPECT_EQ(next_button(page, 1, Direction::down), 3U);
    EXPECT_EQ(next_button(page, 4, Direction::up), 2U);
    EXPECT_EQ(next_button(page, 4, Direction::left), 3U);
    EXPECT_EQ(next_button(page, 1, Direction::up), 0U);
    EXPECT_EQ(next_button(page, 1, Direction::left), 0U);
    EXPECT_EQ(next_button(page, 0, Direction::down), 1U);
    EXPECT_EQ(next_button(page, 9, Direction::down), 1U);
    EXPECT_EQ(next_button(MenuPage{}, 0, Direction::down), 0U);
}

/// Counts the distance across two times: a button straight below wins over a nearer one to the side.
TEST(DvdNavigation, ScoresTheDistanceAcrossTwoTimes) {
    MenuPage page;
    page.items.push_back(button(1, {0.4, 0.1, 0.5, 0.2}));
    page.items.push_back(button(2, {0.6, 0.25, 0.7, 0.35}));  // along 0.15, across 0.2: score 0.55
    page.items.push_back(button(3, {0.4, 0.5, 0.5, 0.6}));    // along 0.4, across 0: score 0.4
    EXPECT_EQ(next_button(page, 1, Direction::down), 3U);
}

/// Uses the neighbour that a button names, and the nearest button when the named one is not a button of the page.
TEST(DvdNavigation, UsesNamedNeighbours) {
    auto page = square_page();
    page.items[1].button()->neighbours[static_cast<usize>(Direction::right)] = 4;
    page.items[1].button()->neighbours[static_cast<usize>(Direction::down)] = 9;
    page.items[1].button()->neighbours[static_cast<usize>(Direction::left)] = 3;
    EXPECT_EQ(next_button(page, 1, Direction::right), 4U);
    EXPECT_EQ(next_button(page, 1, Direction::down), 3U);
    EXPECT_EQ(next_button(page, 1, Direction::left), 3U);
}

/// A project with a main menu (buttons to a title, a scene menu and a playlist), a scene menu of two pages and two
/// titles.
struct Disc {
    Project project;  ///< The project.
    u64 main{0};      ///< The main menu.
    u64 scenes{0};    ///< The scene menu.
    u64 movie{0};     ///< The first title, with a chapter at 10 s.
    u64 extra{0};     ///< The second title.
    u64 chapter{0};   ///< The chapter at 10 s.
    u64 list{0};      ///< The playlist of both titles.

    /// Makes the project.
    Disc() {
        project = new_project("Test", VideoStandard::ntsc, Aspect::standard);
        main = project.menus[0].id;
        movie = add_video_title(project, "Movie", "movie.mp4");
        extra = add_video_title(project, "Extra", "extra.mp4");
        chapter = add_chapter(project, movie, 10 * kTicksPerSecond);
        list = project.new_id();
        project.playlists.push_back(Playlist{list, "All", {movie, extra}, {}});
        scenes = project.new_id();
        Menu scene_menu;
        scene_menu.id = scenes;
        scene_menu.name = "Scenes";
        scene_menu.pages.resize(2);
        scene_menu.pages[0].items.push_back(
            button(project.new_id(), {0.1, 0.3, 0.3, 0.4}, {LinkKind::chapter, movie, 0, chapter}));
        scene_menu.pages[0].items.push_back(button(project.new_id(), {0.6, 0.8, 0.8, 0.9}, {LinkKind::next_page}));
        scene_menu.pages[1].items.push_back(button(project.new_id(), {0.1, 0.8, 0.3, 0.9}, {LinkKind::previous_page}));
        scene_menu.pages[1].items.push_back(button(project.new_id(), {0.6, 0.8, 0.8, 0.9}, {LinkKind::parent_menu}));
        project.menus.push_back(scene_menu);
        auto& items = project.menus[0].pages[0].items;
        items.push_back(button(project.new_id(), {0.1, 0.3, 0.3, 0.4}, {LinkKind::title, movie}));
        items.push_back(button(project.new_id(), {0.1, 0.5, 0.3, 0.6}, {LinkKind::menu, scenes}));
        items.push_back(button(project.new_id(), {0.1, 0.7, 0.3, 0.8}, {LinkKind::playlist, list}));
    }

    /// Gives the id of a button of the main menu by its index (0: play, 1: scenes, 2: play all).
    [[nodiscard]] u64 main_button(usize index) const { return page_buttons(project.menus[0].pages[0])[index]; }
};

/// Starts at the first menu with its first button selected, or plays the first play link.
TEST(DvdNavigation, StartsAtTheFirstPlay) {
    Disc disc;
    Player player(disc.project);
    EXPECT_EQ(player.state().mode, PlayerMode::stopped);
    player.start();
    EXPECT_EQ(player.state().mode, PlayerMode::menu);
    EXPECT_EQ(player.state().menu, disc.main);
    EXPECT_EQ(player.state().selected, disc.main_button(0));

    disc.project.first_play = {LinkKind::title, disc.extra};
    Player intro(disc.project);
    intro.start();
    EXPECT_EQ(intro.state().mode, PlayerMode::title);
    EXPECT_EQ(intro.state().title, disc.extra);

    Project titles_only;
    Title only_title;
    only_title.id = 5;
    titles_only.titles.push_back(only_title);
    Player only(titles_only);
    only.start();
    EXPECT_EQ(only.state().mode, PlayerMode::title);
    EXPECT_EQ(only.state().title, 5U);

    Project empty;
    Player none(empty);
    none.start();
    EXPECT_EQ(none.state().mode, PlayerMode::stopped);
}

/// Moves the selection with the arrow keys and the mouse, and keeps it where no button lies.
TEST(DvdNavigation, MovesTheSelection) {
    Disc disc;
    Player player(disc.project);
    player.start();
    player.press(Direction::down);
    EXPECT_EQ(player.state().selected, disc.main_button(1));
    player.press(Direction::down);
    player.press(Direction::down);
    EXPECT_EQ(player.state().selected, disc.main_button(2));
    player.press(Direction::up);
    EXPECT_EQ(player.state().selected, disc.main_button(1));
    player.select(disc.main_button(0));
    EXPECT_EQ(player.state().selected, disc.main_button(0));
    player.select(9999);
    EXPECT_EQ(player.state().selected, disc.main_button(0));
}

/// Shows the activated colours for 0.25 s, then follows the link of the button.
TEST(DvdNavigation, FollowsTheLinkAfterTheActivatedTime) {
    Disc disc;
    Player player(disc.project);
    player.start();
    player.activate();
    EXPECT_TRUE(player.state().activated);
    player.press(Direction::down);
    EXPECT_EQ(player.state().selected, disc.main_button(0));
    player.advance(kActivatedTime - 1, 0);
    EXPECT_EQ(player.state().mode, PlayerMode::menu);
    player.advance(1, 0);
    EXPECT_EQ(player.state().mode, PlayerMode::title);
    EXPECT_EQ(player.state().title, disc.movie);
    EXPECT_EQ(player.state().time, 0);
}

/// Plays a chapter from its time, turns the pages of a menu and goes back to the parent menu.
TEST(DvdNavigation, FollowsChaptersPagesAndParents) {
    Disc disc;
    Player player(disc.project);
    player.start();
    player.select(disc.main_button(1));
    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().menu, disc.scenes);
    EXPECT_EQ(player.state().page, 0U);

    player.press(Direction::right);
    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().page, 1U);
    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().page, 0U);

    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().mode, PlayerMode::title);
    EXPECT_EQ(player.state().title, disc.movie);
    EXPECT_EQ(player.state().time, 10 * kTicksPerSecond);

    player.menu_key();
    EXPECT_EQ(player.state().menu, disc.main);
    player.follow({LinkKind::menu, disc.scenes, 1});
    EXPECT_EQ(player.state().page, 1U);
    player.press(Direction::right);
    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().menu, disc.main);
    player.follow({LinkKind::menu, disc.scenes});
    player.menu_key();
    EXPECT_EQ(player.state().menu, disc.main);
}

/// Goes back to the menu that played a title at its end, and back through the menus that were shown.
TEST(DvdNavigation, ReturnsToTheCallingMenu) {
    Disc disc;
    Player player(disc.project);
    player.start();
    player.follow({LinkKind::menu, disc.scenes});
    player.follow({LinkKind::title, disc.extra});
    player.advance(5 * kTicksPerSecond, 0);
    EXPECT_EQ(player.state().time, 5 * kTicksPerSecond);
    player.advance(5 * kTicksPerSecond, 8 * kTicksPerSecond);
    EXPECT_EQ(player.state().mode, PlayerMode::menu);
    EXPECT_EQ(player.state().menu, disc.scenes);
    player.follow({LinkKind::calling_menu});
    EXPECT_EQ(player.state().menu, disc.main);
    player.follow({LinkKind::calling_menu});
    EXPECT_EQ(player.state().menu, disc.main);
}

/// Plays the titles of a playlist in order, then runs the end action of the playlist.
TEST(DvdNavigation, PlaysPlaylists) {
    Disc disc;
    disc.project.playlists[0].end_action = {LinkKind::stop};
    Player player(disc.project);
    player.start();
    player.select(disc.main_button(2));
    player.activate();
    finish_activation(player);
    EXPECT_EQ(player.state().title, disc.movie);
    EXPECT_EQ(player.state().playlist, disc.list);
    player.end_of_title();
    EXPECT_EQ(player.state().title, disc.extra);
    EXPECT_EQ(player.state().playlist_index, 1U);
    player.end_of_title();
    EXPECT_EQ(player.state().mode, PlayerMode::stopped);
}

/// Loops a title whose end action is loop, and stops on a stop link.
TEST(DvdNavigation, LoopsAndStopsTitles) {
    Disc disc;
    disc.project.find_title(disc.extra)->end_action = {LinkKind::loop};
    Player player(disc.project);
    player.start();
    player.follow({LinkKind::title, disc.extra});
    player.advance(3 * kTicksPerSecond, 0);
    player.end_of_title();
    EXPECT_EQ(player.state().mode, PlayerMode::title);
    EXPECT_EQ(player.state().time, 0);
    player.follow({LinkKind::stop});
    EXPECT_EQ(player.state(), PlayerState{});
    player.advance(kTicksPerSecond, 0);
    EXPECT_EQ(player.state(), PlayerState{});
}

/// Loops a menu at its length, and holds the last frame of a menu with another end action until the timeout.
TEST(DvdNavigation, RunsMenuEndActionsAfterTheTimeout) {
    Disc disc;
    const s64 length = 10 * kTicksPerSecond;
    Player looping(disc.project);
    looping.start();
    looping.advance(12 * kTicksPerSecond, length);
    EXPECT_EQ(looping.state().mode, PlayerMode::menu);
    EXPECT_EQ(looping.state().time, 2 * kTicksPerSecond);
    looping.advance(120 * kTicksPerSecond, length);
    EXPECT_EQ(looping.state().mode, PlayerMode::menu);

    auto& main = disc.project.menus[0];
    main.end_action = {LinkKind::title, disc.movie};
    main.timeout = 30 * kTicksPerSecond;
    Player timed(disc.project);
    timed.start();
    timed.advance(12 * kTicksPerSecond, length);
    EXPECT_EQ(timed.state().mode, PlayerMode::menu);
    EXPECT_EQ(timed.state().time, length);
    timed.press(Direction::down);
    timed.advance(29 * kTicksPerSecond, length);
    EXPECT_EQ(timed.state().mode, PlayerMode::menu);
    timed.advance(kTicksPerSecond, length);
    EXPECT_EQ(timed.state().mode, PlayerMode::title);
    EXPECT_EQ(timed.state().title, disc.movie);

    main.end_action = {LinkKind::stop};
    Player holding(disc.project);
    holding.start();
    holding.advance(120 * kTicksPerSecond, length);
    EXPECT_EQ(holding.state().mode, PlayerMode::menu);
    EXPECT_EQ(holding.state().time, length);
}

/// Gives a jump command, with a condition r(reg) == value when reg is 0 or more.
ScriptCommand jump(Link link, int reg = -1, u16 value = 0) {
    JumpCommand j{link, std::nullopt};
    if (reg >= 0) {
        j.when = Condition{{OperandKind::reg, static_cast<u16>(reg)}, CompareOp::equal, {OperandKind::value, value}};
    }
    return j;
}

/// Runs the commands of a script: the assignments change the registers, and the first jump that holds runs.
TEST(DvdNavigation, RunsScripts) {
    Disc disc;
    const u64 count = add_script(disc.project, "Count");
    disc.project.find_script(count)->commands = {
        AssignCommand{0, AssignOp::add, {OperandKind::value, 1}},
        jump({LinkKind::title, disc.movie}, 0, 2),
        AssignCommand{1, AssignOp::set, {OperandKind::system, 8}},
    };
    disc.project.menus[0].end_action = {LinkKind::script, count};
    Player player(disc.project);
    player.start();
    player.press(Direction::down);  // The second button: s8 = 2048.
    player.follow({LinkKind::script, count});
    EXPECT_EQ(player.registers()[0], 1U);
    EXPECT_EQ(player.registers()[1], 2048U);
    // No jump held: the last menu page shows again.
    EXPECT_EQ(player.state().mode, PlayerMode::menu);
    EXPECT_EQ(player.state().menu, disc.main);
    player.follow({LinkKind::script, count});
    EXPECT_EQ(player.registers()[0], 2U);
    EXPECT_EQ(player.state().mode, PlayerMode::title);
    EXPECT_EQ(player.state().title, disc.movie);
    EXPECT_EQ(player.system_register(4), 1U);
    EXPECT_EQ(player.system_register(7), 1U);
    player.advance(11 * kTicksPerSecond, 0);
    EXPECT_EQ(player.system_register(7), 2U);
    EXPECT_EQ(player.system_register(3), 0U);

    // A title that ends in a script without a jump goes back to the last menu page.
    disc.project.find_title(disc.movie)->end_action = {LinkKind::script, count};
    Player back(disc.project);
    back.start();
    back.follow({LinkKind::menu, disc.scenes, 1});
    back.follow({LinkKind::title, disc.movie});
    back.end_of_title();
    EXPECT_EQ(back.state().mode, PlayerMode::menu);
    EXPECT_EQ(back.state().menu, disc.scenes);
    EXPECT_EQ(back.state().page, 1U);
    EXPECT_EQ(back.registers()[0], 1U);

    back.start();  // start() clears the registers.
    EXPECT_EQ(back.registers()[0], 0U);
}

/// Does each assign operation with 16-bit wrap, and keeps a register for a division by 0.
TEST(DvdNavigation, AssignsRegisters) {
    Project p = new_project("Test", VideoStandard::ntsc, Aspect::standard);
    const u64 s = add_script(p, "Math");
    /// Gives an assignment with a number.
    auto set = [](u8 reg, AssignOp op, u16 v) {
        return ScriptCommand{AssignCommand{reg, op, {OperandKind::value, v}}};
    };
    p.find_script(s)->commands = {
        set(0, AssignOp::set, 10),     set(0, AssignOp::subtract, 11),
        set(1, AssignOp::set, 7),      set(1, AssignOp::multiply, 6),
        set(1, AssignOp::divide, 5),   set(2, AssignOp::set, 17),
        set(2, AssignOp::modulo, 5),   set(3, AssignOp::set, 12),
        set(3, AssignOp::bit_and, 10), set(4, AssignOp::bit_or, 5),
        set(5, AssignOp::set, 6),      set(5, AssignOp::bit_xor, 3),
        set(6, AssignOp::set, 9),      set(6, AssignOp::divide, 0),
        set(7, AssignOp::random, 6),   ScriptCommand{AssignCommand{8, AssignOp::set, {OperandKind::reg, 1}}},
    };
    Player player(p);
    player.start();
    player.follow({LinkKind::script, s});
    const auto& r = player.registers();
    EXPECT_EQ(r[0], 0xFFFFU);
    EXPECT_EQ(r[1], 8U);
    EXPECT_EQ(r[2], 2U);
    EXPECT_EQ(r[3], 8U);
    EXPECT_EQ(r[4], 5U);
    EXPECT_EQ(r[5], 5U);
    EXPECT_EQ(r[6], 9U);
    EXPECT_GE(r[7], 1U);
    EXPECT_LE(r[7], 6U);
    EXPECT_EQ(r[8], 8U);
}

/// Runs the start script of a menu before the page shows; its jump leaves the menu, and a script that calls itself
/// stops the player.
TEST(DvdNavigation, RunsStartScriptsAndStopsLoops) {
    Disc disc;
    const u64 gate = add_script(disc.project, "Gate");
    disc.project.find_script(gate)->commands = {
        jump({LinkKind::title, disc.extra}, 5, 1),
        AssignCommand{5, AssignOp::set, {OperandKind::value, 1}},
    };
    disc.project.menus[0].start_script = gate;
    Player player(disc.project);
    player.start();
    EXPECT_EQ(player.state().mode, PlayerMode::menu);  // r5 was 0: the menu shows.
    EXPECT_EQ(player.registers()[5], 1U);
    player.follow({LinkKind::menu, disc.main});  // r5 is 1: the start script plays the title.
    EXPECT_EQ(player.state().mode, PlayerMode::title);
    EXPECT_EQ(player.state().title, disc.extra);

    const u64 again = add_script(disc.project, "Again");
    disc.project.find_script(again)->commands = {jump({LinkKind::script, again})};
    Player loop(disc.project);
    loop.start();
    loop.follow({LinkKind::script, again});
    EXPECT_EQ(loop.state().mode, PlayerMode::stopped);
}

}  // namespace
}  // namespace dc::dvd

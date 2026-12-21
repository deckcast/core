// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/vob.hpp>

#include "synthetic_stream.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace dc::dvd {
namespace {

using synthetic::make_stream;

/// Reads a big-endian 16-bit value.
u32 be16(const u8* p) {
    return (static_cast<u32>(p[0]) << 8) | p[1];
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) {
    return (be16(p) << 16) | be16(p + 2);
}

/// Writes bytes into a file of the test folder.
std::filesystem::path write_temp(const std::string& name, const std::vector<u8>& bytes) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dvd_authoring_test";
    std::filesystem::create_directories(dir);
    const auto file = dir / name;
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return file;
}

/// Reads a whole file.
std::vector<u8> read_all(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Finds the VOBUs, their times, their reference pictures and their first audio pack.
TEST(DvdVob, ScansAProgramStream) {
    const auto bytes = make_stream(3, 15, 3003);
    auto scan = scan_program_stream(bytes, 3003);
    ASSERT_TRUE(scan.ok()) << scan.error().message;
    const auto& s = scan.value();
    ASSERT_EQ(s.units.size(), 3U);
    EXPECT_EQ(s.sectors, 3U * 17);
    EXPECT_EQ(s.mux_rate, 25200U);
    EXPECT_EQ(s.units[1].first_sector, 17U);
    EXPECT_EQ(s.units[1].sectors, 17U);
    EXPECT_EQ(s.units[0].start_pts, 45000);
    EXPECT_EQ(s.units[1].start_pts, 45000 + 15 * 3003);
    EXPECT_EQ(s.units[0].end_pts, s.units[1].start_pts);
    EXPECT_EQ(s.units[2].end_pts, 45000 + 45 * 3003);
    EXPECT_EQ(s.units[0].first_audio, 1U);
    EXPECT_EQ(s.units[0].reference_end[0], 3U);  // The I picture ends where the next picture starts.
    EXPECT_EQ(s.units[0].reference_end[1], 4U);
    EXPECT_EQ(s.units[0].reference_end[2], 5U);

    EXPECT_FALSE(scan_program_stream(std::vector<u8>(100, 0), 3003).ok());
    EXPECT_FALSE(scan_program_stream(std::vector<u8>(kSectorSize, 0), 3003).ok());
}

/// Points to the next and the previous VOBU and to the VOBUs at the time spans.
TEST(DvdVob, MakesSearchPointers) {
    std::vector<VobUnit> units(10);
    std::vector<u32> starts;
    for (usize i = 0; i < units.size(); ++i) {
        units[i].start_pts = static_cast<s64>(i) * 45000;  // 0.5 s VOBUs.
        units[i].end_pts = static_cast<s64>(i + 1) * 45000;
        starts.push_back(static_cast<u32>(i * 10));
    }
    const auto p = vobu_search_pointers(units, starts, 4, 0, 9);
    EXPECT_EQ(p[0], 0x80000000U | 10);   // Next VOBU with video.
    EXPECT_EQ(p[1], 0x3fffffffU);        // 120 s: past the cell.
    EXPECT_EQ(p[19], 0x80000000U | 10);  // 0.5 s forward.
    EXPECT_EQ(p[18], 0x80000000U | 20);  // 1 s forward.
    EXPECT_EQ(p[20], 0x80000000U | 10);
    EXPECT_EQ(p[21], 0x80000000U | 10);
    EXPECT_EQ(p[22], 0x80000000U | 10);  // 0.5 s back.
    EXPECT_EQ(p[23], 0x80000000U | 20);  // 1 s back.
    EXPECT_EQ(p[40], 0x3fffffffU);       // 120 s back.
    const auto last = vobu_search_pointers(units, starts, 9, 0, 9);
    EXPECT_EQ(last[0], 0xbfffffffU);
    EXPECT_EQ(last[20], 0x3fffffffU);
}

/// Makes the button commands of each kind of link.
TEST(DvdAuthoring, MapsLinksToCommands) {
    LinkContext c;
    c.pgcn = [](u64 menu, u32 page) { return static_cast<u16>(menu == 7 ? 2 + page : 0); };
    c.ttn = [](u64 id) { return static_cast<u8>(id == 20 ? 1 : id == 30 ? 2 : 0); };
    c.pttn = [](u64, u64 chapter) { return static_cast<u16>(chapter == 21 ? 3 : 0); };
    c.self = 2;
    c.parent = 5;
    c.next_page = 3;
    EXPECT_EQ(menu_link_commands({LinkKind::menu, 7, 1, 0}, c).front(), vm::link_pgcn(3));
    EXPECT_EQ(menu_link_commands({LinkKind::title, 20, 0, 0}, c).front(), vm::jump_vts_tt(1));
    EXPECT_EQ(menu_link_commands({LinkKind::playlist, 30, 0, 0}, c).front(), vm::jump_vts_tt(2));
    EXPECT_EQ(menu_link_commands({LinkKind::chapter, 20, 0, 21}, c).front(), vm::jump_vts_ptt(1, 3));
    EXPECT_EQ(menu_link_commands({LinkKind::parent_menu, 0, 0, 0}, c).front(), vm::link_pgcn(5));
    EXPECT_EQ(menu_link_commands({LinkKind::next_page, 0, 0, 0}, c).front(), vm::link_pgcn(3));
    EXPECT_TRUE(menu_link_commands({LinkKind::previous_page, 0, 0, 0}, c).empty());
    EXPECT_EQ(menu_link_commands({LinkKind::stop, 0, 0, 0}, c).front(), vm::exit());

    const auto back = title_end_commands({LinkKind::calling_menu, 0, 0, 0}, c);
    ASSERT_EQ(back.size(), 1U);
    EXPECT_EQ(back[0], vm::call_ss_vtsm(vm::MenuId::root));
    const auto to_menu = title_end_commands({LinkKind::menu, 7, 0, 0}, c);
    ASSERT_EQ(to_menu.size(), 2U);
    EXPECT_EQ(to_menu[0], vm::set_gprm(0, 2));
    EXPECT_EQ(title_end_commands({LinkKind::stop, 0, 0, 0}, c).front(), vm::exit());
}

/// Compiles assignments, jumps and conditions: the body, then the end command, then the conditional links.
TEST(DvdAuthoring, CompilesScripts) {
    LinkContext c;
    c.pgcn = [](u64 menu, u32 page) { return static_cast<u16>(menu == 7 ? 2 + page : 0); };
    c.ttn = [](u64 id) { return static_cast<u8>(id == 20 ? 1 : 0); };
    c.script = [](u64 id) { return static_cast<u16>(id == 40 ? 5 : 0); };
    c.parent = 1;
    const std::vector<ScriptCommand> commands{
        AssignCommand{0, AssignOp::random, {OperandKind::value, 3}},
        AssignCommand{1, AssignOp::add, {OperandKind::reg, 0}},
        AssignCommand{2, AssignOp::set, {OperandKind::system, 8}},
        JumpCommand{{LinkKind::title, 20, 0, 0},
                    Condition{{OperandKind::reg, 0}, CompareOp::equal, {OperandKind::value, 1}}},
        JumpCommand{{LinkKind::script, 40, 0, 0},
                    Condition{{OperandKind::system, 4}, CompareOp::less, {OperandKind::reg, 1}}},
        JumpCommand{{LinkKind::menu, 7, 1, 0}, std::nullopt},
    };
    const auto out = script_commands(commands, c, vm::link_pgcn(1));
    const std::vector<vm::Command> expected{
        vm::set_gprm(2, vm::SetOp::rnd, 3),
        vm::set_gprm_register(3, vm::SetOp::add, 2),
        vm::set_gprm_register(4, vm::SetOp::mov, vm::sprm(8)),
        vm::go_to_if(2, vm::Compare::equal, 1, 8),
        vm::go_to_if_register(vm::sprm(4), vm::Compare::less, 3, 9),
        vm::link_pgcn(3),
        vm::link_pgcn(1),
        vm::jump_vts_tt(1),
        vm::link_pgcn(5),
    };
    EXPECT_EQ(out, expected);

    // A start script after one command, ending in Break; a link without a target ends the script.
    const auto start = script_commands(
        {JumpCommand{{LinkKind::title, 99, 0, 0}, Condition{{OperandKind::reg, 5}, CompareOp::not_equal, {}}}}, c,
        vm::break_commands(), 2);
    EXPECT_EQ(start, (std::vector<vm::Command>{vm::go_to_if(7, vm::Compare::not_equal, 0, 4), vm::break_commands(),
                                               vm::break_commands()}));

    EXPECT_EQ(menu_link_commands({LinkKind::script, 40, 0, 0}, c).front(), vm::link_pgcn(5));
    EXPECT_EQ(title_end_commands({LinkKind::script, 40, 0, 0}, c),
              (std::vector<vm::Command>{vm::set_gprm(kScriptPgcRegister, 5), vm::call_ss_vtsm(vm::MenuId::root)}));
    EXPECT_EQ(title_end_commands({LinkKind::script, 41, 0, 0}, c).front(), vm::exit());
}

/// Tells if the bytes of the commands are in a file, one after the other.
bool has_commands(const std::vector<u8>& file, const std::vector<vm::Command>& commands) {
    std::vector<u8> needle;
    for (const auto& c : commands) {
        needle.insert(needle.end(), c.bytes.begin(), c.bytes.end());
    }
    return std::search(file.begin(), file.end(), needle.begin(), needle.end()) != file.end();
}

/// Authors a disc with a script button, a start script, a title that ends in a script and a first play script.
TEST(DvdAuthoring, AuthorsScripts) {
    auto project = new_project("Test", VideoStandard::ntsc, Aspect::standard);
    const u64 a = add_video_title(project, "A", "a.mpg");
    const u64 menu = project.menus[0].id;
    const u64 pick = add_script(project, "Pick");
    project.find_script(pick)->commands = {
        AssignCommand{0, AssignOp::add, {OperandKind::value, 1}},
        JumpCommand{{LinkKind::title, a, 0, 0},
                    Condition{{OperandKind::reg, 0}, CompareOp::greater_eq, {OperandKind::value, 2}}},
    };
    const u64 gate = add_script(project, "Gate");
    project.find_script(gate)->commands = {AssignCommand{13, AssignOp::set, {OperandKind::value, 7}}};
    project.menus[0].start_script = gate;
    project.find_title(a)->end_action = {LinkKind::script, pick, 0, 0};
    project.first_play = {LinkKind::script, pick, 0, 0};
    MenuItem item;
    item.id = project.new_id();
    item.rect = {0.2, 0.4, 0.6, 0.5};
    item.content = ButtonItem{"Pick", {}, {}, {LinkKind::script, pick, 0, 0}, {}};
    project.menus[0].pages[0].items.push_back(item);

    AuthorInput input;
    input.pages.push_back({menu, 0, write_temp("menu-script.mpg", make_stream(1, 15, 3003))});
    input.titles.push_back({a, write_temp("a-script.mpg", make_stream(2, 15, 3003))});
    const auto out = std::filesystem::temp_directory_path() / "dc_dvd_authoring_test" / "scripts";
    std::filesystem::remove_all(out);
    auto report = author_video_ts(project, input, out);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().menu_pgcs, 4U);  // The router, the page and two scripts (PGC 3 and 4).

    const auto vts = read_all(out / "VIDEO_TS" / "VTS_01_0.IFO");
    // The router: GPRM1 names a script (lines 1-2), the page (line 3), the first page (line 4), then the links.
    EXPECT_TRUE(has_commands(vts, {vm::go_to_if(1, vm::Compare::equal, 3, 5), vm::go_to_if(1, vm::Compare::equal, 4, 7),
                                   vm::link_pgcn_if(0, vm::Compare::equal, 2, 2), vm::link_pgcn(2), vm::set_gprm(1, 0),
                                   vm::link_pgcn(3), vm::set_gprm(1, 0), vm::link_pgcn(4)}));
    // The page runs its start script after it notes its number, then plays.
    EXPECT_TRUE(has_commands(vts, {vm::set_gprm(0, 2), vm::set_gprm(15, vm::SetOp::mov, 7), vm::break_commands()}));
    // The script PGC.
    EXPECT_TRUE(has_commands(vts, {vm::set_gprm(2, vm::SetOp::add, 1), vm::go_to_if(2, vm::Compare::greater_eq, 2, 4),
                                   vm::link_pgcn(1), vm::jump_vts_tt(1)}));
    // The title end action calls the script through the router.
    EXPECT_TRUE(has_commands(vts, {vm::set_gprm(1, 3), vm::call_ss_vtsm(vm::MenuId::root)}));
    const auto vmg = read_all(out / "VIDEO_TS" / "VIDEO_TS.IFO");
    EXPECT_TRUE(has_commands(vmg, {vm::set_gprm(0, 0), vm::set_gprm(1, 3), vm::jump_ss_vtsm(1, 1, vm::MenuId::root)}));
    const auto menu_vob = read_all(out / "VIDEO_TS" / "VTS_01_0.VOB");
    EXPECT_TRUE(has_commands(menu_vob, {vm::link_pgcn(3)}));  // The button.
}

/// Authors a disc with a menu of two buttons and two titles with chapters, and checks the IFO files and NAV packs.
TEST(DvdAuthoring, AuthorsAVideoTsFolder) {
    auto project = new_project("Test", VideoStandard::ntsc, Aspect::standard);
    const u64 a = add_video_title(project, "A", "a.mpg");
    const u64 b = add_video_title(project, "B", "b.mpg");
    add_chapter(project, a, 2 * kTicksPerSecond, "Second");
    const u64 menu = project.menus[0].id;
    for (const u64 t : {a, b}) {
        MenuItem item;
        item.id = project.new_id();
        item.rect = {0.2, t == a ? 0.4 : 0.6, 0.6, t == a ? 0.5 : 0.7};
        ButtonItem button;
        button.label = t == a ? "A" : "B";
        button.link = {LinkKind::title, t, 0, 0};
        item.content = button;
        project.menus[0].pages[0].items.push_back(item);
    }

    AuthorInput input;
    input.pages.push_back({menu, 0, write_temp("menu.mpg", make_stream(1, 15, 3003))});
    input.titles.push_back({a, write_temp("a.mpg", make_stream(8, 15, 3003))});
    input.titles.push_back({b, write_temp("b.mpg", make_stream(2, 15, 3003))});
    const auto out = std::filesystem::temp_directory_path() / "dc_dvd_authoring_test" / "disc";
    std::filesystem::remove_all(out);
    std::vector<u64> steps;
    auto report = author_video_ts(project, input, out, [&](u64 done, u64) { steps.push_back(done); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().menu_pgcs, 2U);
    EXPECT_EQ(report.value().title_pgcs, 2U);
    EXPECT_TRUE(std::filesystem::is_directory(out / "AUDIO_TS"));
    const auto vts_dir = out / "VIDEO_TS";
    for (const char* name :
         {"VIDEO_TS.IFO", "VIDEO_TS.BUP", "VTS_01_0.IFO", "VTS_01_0.BUP", "VTS_01_0.VOB", "VTS_01_1.VOB"}) {
        EXPECT_TRUE(std::filesystem::exists(vts_dir / name)) << name;
    }
    EXPECT_FALSE(steps.empty());

    const auto vmg = read_all(vts_dir / "VIDEO_TS.IFO");
    ASSERT_GE(vmg.size(), 3 * kSectorSize);
    EXPECT_EQ(std::string(vmg.begin(), vmg.begin() + 12), "DVDVIDEO-VMG");
    EXPECT_EQ(be16(vmg.data() + 0x3e), 1U);
    const u32 tt = be32(vmg.data() + 0xc4) * kSectorSize;
    EXPECT_EQ(be16(vmg.data() + tt), 2U);
    EXPECT_EQ(be16(vmg.data() + tt + 8 + 2), 2U);  // Title A has two chapters.
    EXPECT_EQ(be32(vmg.data() + tt + 8 + 8), 2 * (vmg.size() / kSectorSize));
    EXPECT_EQ(vmg[0x400 + 0xec + 8 + 8 + 5], 0x83);  // First play: GPRM0 = 0, JumpSS to the root menu.

    const auto vts = read_all(vts_dir / "VTS_01_0.IFO");
    EXPECT_EQ(std::string(vts.begin(), vts.begin() + 12), "DVDVIDEO-VTS");
    const u32 vts_sectors = static_cast<u32>(vts.size() / kSectorSize);
    const auto menu_vob = read_all(vts_dir / "VTS_01_0.VOB");
    const auto title_vob = read_all(vts_dir / "VTS_01_1.VOB");
    EXPECT_EQ(be32(vts.data() + 0xc0), vts_sectors);
    EXPECT_EQ(be32(vts.data() + 0xc4), vts_sectors + menu_vob.size() / kSectorSize);
    EXPECT_EQ(be32(vts.data() + 0x0c), 2 * vts_sectors + (menu_vob.size() + title_vob.size()) / kSectorSize - 1);
    EXPECT_EQ(title_vob.size(), (8 + 2) * 17 * kSectorSize);

    // Title PGC table: two titles, the first with two cells (one for each chapter).
    const u32 pgcit = be32(vts.data() + 0xcc) * kSectorSize;
    EXPECT_EQ(be16(vts.data() + pgcit), 2U);
    EXPECT_EQ(vts[pgcit + 8], 0x81);
    const u32 pgc1 = pgcit + be32(vts.data() + pgcit + 12);
    EXPECT_EQ(vts[pgc1 + 2], 2);  // Programs.
    EXPECT_EQ(vts[pgc1 + 3], 2);  // Cells.

    // The NAV packs of the title VOB are filled: the sector of each pack and the VOB and cell numbers.
    const u8* nav = title_vob.data() + 4 * 17 * kSectorSize;  // The fifth VOBU of title A (2 s: the second cell).
    EXPECT_EQ(be32(nav + 0x2d), 4U * 17);
    EXPECT_EQ(be32(nav + 0x40b), 4U * 17);
    EXPECT_EQ(be32(nav + 0x40f), 16U);
    EXPECT_EQ(be16(nav + 0x41f), 1U);
    EXPECT_EQ(nav[0x422], 2);
    const u8* nav_b = title_vob.data() + 8 * 17 * kSectorSize;
    EXPECT_EQ(be16(nav_b + 0x41f), 2U);
    EXPECT_EQ(nav_b[0x422], 1);

    // The menu VOB has the sub-picture packs after its NAV pack, and the highlight of the two buttons.
    ASSERT_GT(menu_vob.size(), 17 * kSectorSize);
    const u8* menu_nav = menu_vob.data();
    EXPECT_EQ(be16(menu_nav + 0x8d), 1U);
    EXPECT_EQ(menu_nav[0x9e], 2);  // Two buttons.
    EXPECT_EQ(menu_vob[kSectorSize + 17], 0xbd);
    EXPECT_EQ(menu_vob[kSectorSize + 28], 0x20);
    const u8* button1 = menu_nav + 0xbb;
    EXPECT_EQ(std::memcmp(button1 + 10, vm::jump_vts_tt(1).bytes.data(), 8), 0);
    EXPECT_EQ(button1[7], 2);  // Down goes to button 2.

    // The readers of step 10 read the folder back: the titles, the chapters, the menus and the buttons.
    auto vmg_read = read_video_manager_ifo(vmg);
    ASSERT_TRUE(vmg_read.ok()) << vmg_read.error().message;
    EXPECT_EQ(vmg_read.value().title_sets, 1U);
    ASSERT_EQ(vmg_read.value().vmg.titles.size(), 2U);
    EXPECT_EQ(vmg_read.value().vmg.titles[0].chapters, 2U);
    auto vts_read = read_title_set_ifo(vts);
    ASSERT_TRUE(vts_read.ok()) << vts_read.error().message;
    const auto& set = vts_read.value();
    EXPECT_EQ(set.title_pgcs.size(), 2U);
    ASSERT_EQ(set.chapters.size(), 2U);
    EXPECT_EQ(set.chapters[0].size(), 2U);
    EXPECT_EQ(set.menu_pgcs.size(), 2U);
    EXPECT_EQ(set.menu_vob_sectors, menu_vob.size() / kSectorSize);
    EXPECT_EQ(set.title_vob_sectors, title_vob.size() / kSectorSize);
    ASSERT_FALSE(set.menu_cells.empty());
    auto highlight =
        read_cell_highlight(vts_dir / "VTS_01_0.VOB", set.menu_cells[0].first_sector, set.menu_cells[0].last_sector);
    ASSERT_TRUE(highlight.ok()) << highlight.error().message;
    ASSERT_TRUE(highlight.value().has_value());
    const auto& buttons = highlight.value()->buttons;
    ASSERT_EQ(buttons.size(), 2U);
    EXPECT_EQ(buttons[0].command, vm::jump_vts_tt(1));
    EXPECT_EQ(buttons[0].neighbours[1], 2);
    EXPECT_NEAR(buttons[0].left, 0.2 * 720, 2.0);
    EXPECT_NEAR(buttons[1].top, 0.6 * 480, 2.0);
    EXPECT_FALSE(read_highlight(title_vob.data() + kSectorSize).has_value());  // Not a NAV pack.
    EXPECT_FALSE(read_cell_highlight(vts_dir / "missing.VOB", 0, 1).ok());
}

/// Counts the places of the bytes of a command in a file.
usize count_command(const std::vector<u8>& file, const vm::Command& command) {
    usize count = 0;
    for (auto it = file.begin();; ++it) {
        it = std::search(it, file.end(), command.bytes.begin(), command.bytes.end());
        if (it == file.end()) {
            return count;
        }
        ++count;
    }
}

/// A moving menu that loops plays again from its start (a post-command to itself); a still menu holds its picture.
TEST(DvdAuthoring, ReplaysMovingMenus) {
    auto project = new_project("Test", VideoStandard::ntsc, Aspect::standard);
    const u64 a = add_video_title(project, "A", "a.mpg");
    const u64 menu = project.menus[0].id;
    const auto stream = write_temp("menu-moving.mpg", make_stream(2, 15, 3003));
    const auto title = write_temp("a-moving.mpg", make_stream(1, 15, 3003));
    std::vector<std::vector<u8>> ifos;
    for (const bool moving : {false, true}) {
        AuthorInput input;
        input.pages.push_back({menu, 0, stream, moving});
        input.titles.push_back({a, title});
        const auto out =
            std::filesystem::temp_directory_path() / "dc_dvd_authoring_test" / (moving ? "moving" : "still");
        std::filesystem::remove_all(out);
        auto report = author_video_ts(project, input, out);
        ASSERT_TRUE(report.ok()) << report.error().message;
        ifos.push_back(read_all(out / "VIDEO_TS" / "VTS_01_0.IFO"));
    }
    EXPECT_EQ(count_command(ifos[1], vm::link_pgcn(2)), count_command(ifos[0], vm::link_pgcn(2)) + 1);
}

/// Refuses a project without the stream of a title or a menu page.
TEST(DvdAuthoring, RefusesMissingStreams) {
    auto project = new_project("Test", VideoStandard::pal, Aspect::widescreen);
    add_video_title(project, "A", "a.mpg");
    const auto out = std::filesystem::temp_directory_path() / "dc_dvd_authoring_test" / "missing";
    EXPECT_FALSE(author_video_ts(project, {}, out).ok());
    AuthorInput input;
    input.pages.push_back({project.menus[0].id, 0, write_temp("menu-pal.mpg", make_stream(1, 12, 3600))});
    auto r = author_video_ts(project, input, out);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("\"A\""), std::string::npos) << r.error().message;
}

}  // namespace
}  // namespace dc::dvd

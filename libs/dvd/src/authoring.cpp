// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/authoring.hpp>

#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/navigation.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <system_error>

namespace dc::dvd {
namespace {

/// Gives a contrast (0 to 15) from an alpha (0 to 255).
u8 contrast_of(u8 alpha) {
    return static_cast<u8>((alpha * 15 + 127) / 255);
}

/// Gives the pixel position of a fraction of the frame, kept in the frame.
u16 pixel(double fraction, u32 size) {
    return static_cast<u16>(std::clamp(std::lround(fraction * size), 0L, static_cast<long>(size)));
}

/// One encoded stream after the scan, with its place in its VOBS.
struct PlacedStream {
    std::filesystem::path file;         ///< The source file (empty for a stream in memory).
    std::vector<u8> bytes;              ///< The stream in memory (menu pages with their sub-picture packs).
    ProgramStream scan;                 ///< The VOBUs.
    u32 first_sector{0};                ///< The first sector in the VOBS.
    u16 vob_id{1};                      ///< The VOB number.
    std::vector<usize> cell_first;      ///< The first VOBU of each cell.
    std::optional<PageHighlight> page;  ///< The highlight of a menu page.
    bool moving{false};                 ///< A menu page that moves or has music.
};

/// Gives the first VOBU of each cell of a title: one cell for each chapter, at the first VOBU at or after its time.
/// Gives also the program (from 1) of each chapter.
std::vector<usize> chapter_cells(const ProgramStream& scan, const Title& title, s64 frame,
                                 std::vector<u16>& chapter_programs) {
    std::vector<usize> firsts{0};
    chapter_programs.clear();
    for (const auto& chapter : title.chapters) {
        usize j = 0;
        while (j + 1 < scan.units.size() && scan.units[j].start_pts - scan.first_pts < chapter.time - frame / 2) {
            ++j;
        }
        if (j != firsts.back() && j > firsts.back()) {
            firsts.push_back(j);
        }
        chapter_programs.push_back(static_cast<u16>(firsts.size()));
    }
    if (chapter_programs.empty()) {
        chapter_programs.push_back(1);
    }
    return firsts;
}

/// Makes the cells of a placed stream and the cell addresses.
std::vector<IfoCell> make_cells(const PlacedStream& s, s64 frame, u8 still) {
    std::vector<IfoCell> cells;
    for (usize c = 0; c < s.cell_first.size(); ++c) {
        const usize first = s.cell_first[c];
        const usize last = c + 1 < s.cell_first.size() ? s.cell_first[c + 1] - 1 : s.scan.units.size() - 1;
        const auto& fu = s.scan.units[first];
        const auto& lu = s.scan.units[last];
        IfoCell cell;
        cell.frames = std::max<s64>(1, (lu.end_pts - fu.start_pts + frame / 2) / frame);
        cell.first_sector = s.first_sector + fu.first_sector;
        cell.last_vobu_sector = s.first_sector + lu.first_sector;
        cell.last_sector = s.first_sector + lu.first_sector + lu.sectors - 1;
        cell.vob_id = s.vob_id;
        cell.cell_id = static_cast<u8>(c + 1);
        cell.stc_discontinuity = c == 0;
        cells.push_back(cell);
    }
    if (!cells.empty()) {
        cells.back().still = still;
    }
    return cells;
}

/// Writes sectors into VOB files and starts a new file at the size limit.
class VobWriter {
public:
    /// Keeps the folder, the first file number and the size limit.
    VobWriter(std::filesystem::path folder, int first_number, bool split)
        : folder_(std::move(folder)), number_(first_number), split_(split) {}

    /// Writes one sector.
    Result<void> write(const u8* sector) {
        if (!out_.is_open() || (split_ && in_file_ >= kMaxVobSectors)) {
            if (auto r = open_next(); !r.ok()) {
                return r;
            }
        }
        out_.write(reinterpret_cast<const char*>(sector), static_cast<std::streamsize>(kSectorSize));
        if (!out_) {
            return fail(ErrorCode::io, "The file " + files_.back().string() + " could not be written");
        }
        ++in_file_;
        return {};
    }

    /// Closes the last file.
    Result<void> close() {
        if (out_.is_open()) {
            out_.close();
            if (!out_) {
                return fail(ErrorCode::io, "The file " + files_.back().string() + " could not be closed");
            }
        }
        return {};
    }

    /// Gives the files written.
    [[nodiscard]] const std::vector<std::filesystem::path>& files() const noexcept { return files_; }

private:
    /// Opens VTS_01_n.VOB.
    Result<void> open_next() {
        if (out_.is_open()) {
            out_.close();
        }
        char name[32];
        std::snprintf(name, sizeof name, "VTS_01_%d.VOB", number_++);
        files_.push_back(folder_ / name);
        out_.open(files_.back(), std::ios::binary | std::ios::trunc);
        if (!out_) {
            return fail(ErrorCode::io, "The file " + files_.back().string() + " could not be made");
        }
        in_file_ = 0;
        return {};
    }

    std::filesystem::path folder_;
    int number_;
    bool split_;
    std::ofstream out_;
    u32 in_file_{0};
    std::vector<std::filesystem::path> files_;
};

/// Writes a whole file.
Result<void> write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "The file " + file.string() + " could not be written");
    }
    return {};
}

/// Reads a whole file.
Result<std::vector<u8>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "The stream " + file.string() + " could not be opened");
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return bytes;
}

/// Puts sub-picture packs after the first NAV pack of a menu stream and moves the VOBU data to match.
void insert_subpicture(PlacedStream& s, const std::vector<std::array<u8, kSectorSize>>& packs) {
    const auto n = static_cast<u32>(packs.size());
    const usize at = (static_cast<usize>(s.scan.units.front().first_sector) + 1) * kSectorSize;
    std::vector<u8> extra;
    for (const auto& p : packs) {
        extra.insert(extra.end(), p.begin(), p.end());
    }
    s.bytes.insert(s.bytes.begin() + static_cast<std::ptrdiff_t>(at), extra.begin(), extra.end());
    auto& first = s.scan.units.front();
    first.sectors += n;
    first.first_subpicture = 1;
    if (first.first_audio) {
        *first.first_audio += n;
    }
    for (auto& r : first.reference_end) {
        if (r != 0) {
            r += n;
        }
    }
    for (usize i = 1; i < s.scan.units.size(); ++i) {
        s.scan.units[i].first_sector += n;
    }
    s.scan.sectors += n;
}

/// Gives the SCR of the pack after the first NAV pack, for the sub-picture packs.
s64 scr_after_nav(const PlacedStream& s) {
    const usize at = (static_cast<usize>(s.scan.units.front().first_sector) + 1) * kSectorSize;
    if (at + 14 > s.bytes.size()) {
        return s.scan.units.front().scr;
    }
    return detail::get_scr(s.bytes.data() + at + 4);
}

/// Fills the NAV packs of a stream that is read sector by sector, and writes it.
class NavFiller {
public:
    /// Keeps the stream and the facts of the disc.
    NavFiller(const PlacedStream& s, bool ntsc) : s_(s), ntsc_(ntsc) {
        starts_.reserve(s.scan.units.size());
        for (const auto& u : s.scan.units) {
            starts_.push_back(s.first_sector + u.first_sector);
        }
    }

    /// Fills the sector when it is the NAV pack of a VOBU.
    Result<void> sector(u8* p, u32 index) {
        while (next_ < s_.scan.units.size() && s_.scan.units[next_].first_sector < index) {
            ++next_;
        }
        if (next_ >= s_.scan.units.size() || s_.scan.units[next_].first_sector != index) {
            return {};
        }
        const usize i = next_;
        usize cell = 0;
        while (cell + 1 < s_.cell_first.size() && s_.cell_first[cell + 1] <= i) {
            ++cell;
        }
        const usize cell_first = s_.cell_first[cell];
        const usize cell_last =
            cell + 1 < s_.cell_first.size() ? s_.cell_first[cell + 1] - 1 : s_.scan.units.size() - 1;
        NavPackData d;
        d.lbn = starts_[i];
        d.unit = &s_.scan.units[i];
        d.cell_start_pts = s_.scan.units[cell_first].start_pts;
        d.ntsc = ntsc_;
        d.vob_id = s_.vob_id;
        d.cell_id = static_cast<u8>(cell + 1);
        d.vob_start_pts = s_.scan.first_pts;
        d.vob_end_pts = s_.scan.end_pts;
        d.last_in_stream = i + 1 == s_.scan.units.size();
        d.search = vobu_search_pointers(s_.scan.units, starts_, i, cell_first, cell_last);
        if (s_.page) {
            d.highlight = &s_.page->highlight;
            d.subpicture_stream = true;
        }
        ++next_;
        return fill_nav_pack(p, d);
    }

private:
    const PlacedStream& s_;
    bool ntsc_;
    std::vector<u32> starts_;
    usize next_{0};
};

/// Finds the menu with a button that links to a menu, else the first menu.
const Menu* parent_of(const Project& project, u64 menu) {
    for (const auto& m : project.menus) {
        if (m.id == menu) {
            continue;
        }
        for (const auto& page : m.pages) {
            for (const auto& item : page.items) {
                const auto* b = item.button();
                if (b != nullptr && b->link.kind == LinkKind::menu && b->link.target == menu) {
                    return &m;
                }
            }
        }
    }
    return project.menus.empty() ? nullptr : &project.menus.front();
}

}  // namespace

/// Maps each kind of link to LinkPGCN, JumpVTS_TT, JumpVTS_PTT or Exit.
std::vector<vm::Command> menu_link_commands(const Link& link, const LinkContext& c) {
    /// Gives LinkPGCN to a PGC, or nothing when there is no PGC.
    auto link_to = [](u16 pgcn) {
        return pgcn == 0 ? std::vector<vm::Command>{} : std::vector<vm::Command>{vm::link_pgcn(pgcn)};
    };
    switch (link.kind) {
        case LinkKind::none: return {};
        case LinkKind::menu: return link_to(c.pgcn ? c.pgcn(link.target, link.page) : 0);
        case LinkKind::title:
        case LinkKind::playlist: {
            const u8 ttn = c.ttn ? c.ttn(link.target) : 0;
            return ttn == 0 ? std::vector<vm::Command>{} : std::vector<vm::Command>{vm::jump_vts_tt(ttn)};
        }
        case LinkKind::chapter: {
            const u8 ttn = c.ttn ? c.ttn(link.target) : 0;
            const u16 pttn = c.pttn ? c.pttn(link.target, link.chapter) : 0;
            if (ttn == 0) {
                return {};
            }
            return {pttn > 1 ? vm::jump_vts_ptt(ttn, pttn) : vm::jump_vts_tt(ttn)};
        }
        case LinkKind::parent_menu:
        case LinkKind::calling_menu: return link_to(c.parent);
        case LinkKind::previous_page: return link_to(c.previous_page);
        case LinkKind::next_page: return link_to(c.next_page);
        case LinkKind::loop: return link_to(c.self);
        case LinkKind::stop: return {vm::exit()};
        case LinkKind::script: return link_to(c.script ? c.script(link.target) : 0);
    }
    return {};
}

/// Goes to menus through CallSS to the root menu (the router), and plays titles with JumpVTS_TT.
std::vector<vm::Command> title_end_commands(const Link& link, const LinkContext& c) {
    switch (link.kind) {
        case LinkKind::menu: {
            const u16 pgcn = c.pgcn ? c.pgcn(link.target, link.page) : 0;
            if (pgcn == 0) {
                return {vm::call_ss_vtsm(vm::MenuId::root)};
            }
            return {vm::set_gprm(kPageRegister, pgcn), vm::call_ss_vtsm(vm::MenuId::root)};
        }
        case LinkKind::title:
        case LinkKind::playlist:
        case LinkKind::chapter: {
            auto commands = menu_link_commands(link, c);
            return commands.empty() ? std::vector<vm::Command>{vm::exit()} : commands;
        }
        case LinkKind::loop: return {vm::link_sub(vm::LinkSub::top_pgc)};
        case LinkKind::script: {
            const u16 pgcn = c.script ? c.script(link.target) : 0;
            if (pgcn == 0) {
                return {vm::exit()};
            }
            return {vm::set_gprm(kScriptPgcRegister, pgcn), vm::call_ss_vtsm(vm::MenuId::root)};
        }
        case LinkKind::stop:
        case LinkKind::none: return {vm::exit()};
        case LinkKind::parent_menu:
        case LinkKind::calling_menu:
        case LinkKind::previous_page:
        case LinkKind::next_page: return {vm::call_ss_vtsm(vm::MenuId::root)};
    }
    return {vm::exit()};
}

namespace {

/// Gives the operand byte of a script register or a system register.
u8 register_byte(const Operand& o) {
    return o.kind == OperandKind::system ? vm::sprm(static_cast<u8>(o.value)) : script_gprm(static_cast<u8>(o.value));
}

/// Gives the set operation of an assign operation.
vm::SetOp set_op(AssignOp op) {
    switch (op) {
        case AssignOp::set: return vm::SetOp::mov;
        case AssignOp::add: return vm::SetOp::add;
        case AssignOp::subtract: return vm::SetOp::sub;
        case AssignOp::multiply: return vm::SetOp::mul;
        case AssignOp::divide: return vm::SetOp::div;
        case AssignOp::modulo: return vm::SetOp::mod;
        case AssignOp::bit_and: return vm::SetOp::bit_and;
        case AssignOp::bit_or: return vm::SetOp::bit_or;
        case AssignOp::bit_xor: return vm::SetOp::bit_xor;
        case AssignOp::random: return vm::SetOp::rnd;
    }
    return vm::SetOp::mov;
}

/// Gives the VM compare of a compare operation.
vm::Compare compare_op(CompareOp op) {
    switch (op) {
        case CompareOp::equal: return vm::Compare::equal;
        case CompareOp::not_equal: return vm::Compare::not_equal;
        case CompareOp::greater_eq: return vm::Compare::greater_eq;
        case CompareOp::greater: return vm::Compare::greater;
        case CompareOp::less_eq: return vm::Compare::less_eq;
        case CompareOp::less: return vm::Compare::less;
        case CompareOp::bit_and: return vm::Compare::bit_and;
    }
    return vm::Compare::equal;
}

}  // namespace

/// Writes the body, then at_end, then one line for the link of each jump with a condition.
std::vector<vm::Command> script_commands(const std::vector<ScriptCommand>& commands, const LinkContext& context,
                                         const vm::Command& at_end, u8 first_line) {
    std::vector<vm::Command> body;
    std::vector<vm::Command> targets;
    const auto end_line = static_cast<u8>(first_line + commands.size());
    /// Gives the one command of a link, or at_end for a link that compiles to nothing.
    auto link_command = [&](const Link& link) {
        const auto c = menu_link_commands(link, context);
        return c.empty() ? at_end : c.front();
    };
    for (const auto& command : commands) {
        if (const auto* a = std::get_if<AssignCommand>(&command)) {
            const u8 reg = script_gprm(a->reg);
            body.push_back(a->value.kind == OperandKind::value
                               ? vm::set_gprm(reg, set_op(a->op), a->value.value)
                               : vm::set_gprm_register(reg, set_op(a->op), register_byte(a->value)));
            continue;
        }
        const auto& jump = std::get<JumpCommand>(command);
        if (!jump.when) {
            body.push_back(link_command(jump.link));
            continue;
        }
        const auto line = static_cast<u8>(end_line + 1 + targets.size());
        const auto& w = *jump.when;
        const u8 left = register_byte(w.left);
        body.push_back(w.right.kind == OperandKind::value
                           ? vm::go_to_if(left, compare_op(w.compare), w.right.value, line)
                           : vm::go_to_if_register(left, compare_op(w.compare), register_byte(w.right), line));
        targets.push_back(link_command(jump.link));
    }
    body.push_back(at_end);
    body.insert(body.end(), targets.begin(), targets.end());
    return body;
}

/// Draws each button, gives it its neighbours and its command, and converts the colour sets.
PageHighlight page_highlight(const Project& project, const Menu& menu, u32 page_index, const LinkContext& context) {
    const u32 width = frame_width(project.standard);
    const u32 height = frame_height(project.standard);
    PageHighlight out{SubpictureImage(width, height), {}, {}, {}};
    for (usize s = 0; s < kColorSets; ++s) {
        for (usize k = 0; k < 4; ++k) {
            const auto& c = project.color_sets[s].colors[k];
            out.palette[4 * s + k] = palette_entry(c.r, c.g, c.b);
        }
    }
    /// Gives the palette indexes and contrasts of a colour set, or transparent when there is none.
    auto set_colors = [&](std::optional<usize> set, std::array<u8, 4>& color, std::array<u8, 4>& contrast) {
        for (usize k = 0; k < 4; ++k) {
            color[k] = set ? static_cast<u8>(4 * (*set % kColorSets) + k) : 0;
            contrast[k] = set ? contrast_of(project.color_sets[*set % kColorSets].colors[k].a) : 0;
        }
        contrast[0] = 0;  // The background code stays transparent.
    };
    set_colors(menu.colors.inactive, out.colors.color, out.colors.contrast);
    auto& group = out.highlight.groups[0];
    set_colors(menu.colors.selected, group.selected_color, group.selected_contrast);
    set_colors(menu.colors.activated, group.action_color, group.action_contrast);

    if (page_index >= menu.pages.size()) {
        return out;
    }
    const auto& page = menu.pages[page_index];
    const auto ids = page_buttons(page);
    /// Gives the number (from 1) of a button id, or the number of the button itself.
    auto number_of = [&](u64 id, u8 self) {
        const auto it = std::find(ids.begin(), ids.end(), id);
        return it == ids.end() ? self : static_cast<u8>(it - ids.begin() + 1);
    };
    for (usize i = 0; i < ids.size() && i < 36; ++i) {
        const auto& item = *std::find_if(page.items.begin(), page.items.end(), [&](const MenuItem& m) {
            /// Compares the id of an item.
            return m.id == ids[i];
        });
        const auto self = static_cast<u8>(i + 1);
        HighlightButton b;
        b.left = pixel(item.rect.left, width);
        b.top = pixel(item.rect.top, height);
        b.right = static_cast<u16>(std::max<int>(b.left, pixel(item.rect.right, width) - 1));
        b.bottom = static_cast<u16>(std::max<int>(b.top, pixel(item.rect.bottom, height) - 1));
        b.color_set = 1;
        const Direction directions[] = {Direction::up, Direction::down, Direction::left, Direction::right};
        for (usize k = 0; k < 4; ++k) {
            const u64 next = next_button(page, ids[i], directions[k]);
            b.neighbours[k] = next == 0 ? self : number_of(next, self);
        }
        const auto commands = menu_link_commands(item.button()->link, context);
        b.command = commands.empty() ? vm::nop() : commands.front();
        out.highlight.buttons.push_back(b);
        out.image.fill(b.left, b.top, b.right + 1u, b.bottom + 1u, 1);
        out.image.frame(b.left, b.top, b.right + 1u, b.bottom + 1u, 2, 2);
    }
    return out;
}

/// Scans the streams, places them in the VOBS, writes the VOB files with filled NAV packs, then the IFO files.
Result<AuthorReport> author_video_ts(const Project& project, const AuthorInput& input,
                                     const std::filesystem::path& folder, const AuthorProgress& progress,
                                     const std::atomic<bool>* cancel) {
    if (project.menus.empty()) {
        return fail(ErrorCode::invalid_argument, "The project has no menu");
    }
    if (project.titles.size() + project.playlists.size() > 99) {
        return fail(ErrorCode::invalid_argument, "A disc holds at most 99 titles and playlists");
    }
    const bool ntsc = project.standard == VideoStandard::ntsc;
    const s64 frame = frame_ticks(project.standard);

    // The numbers of the menu pages (PGC 1 is the router) and of the titles and playlists.
    std::map<std::pair<u64, u32>, u16> page_pgcn;
    std::vector<std::pair<const Menu*, u32>> pages;
    for (const auto& m : project.menus) {
        for (u32 p = 0; p < m.pages.size(); ++p) {
            page_pgcn[{m.id, p}] = static_cast<u16>(pages.size() + 2);
            pages.emplace_back(&m, p);
        }
    }
    std::map<u64, u16> script_pgcn;
    for (usize i = 0; i < project.scripts.size(); ++i) {
        script_pgcn[project.scripts[i].id] = static_cast<u16>(pages.size() + i + 2);
    }
    if (pages.size() + project.scripts.size() > 126) {
        return fail(ErrorCode::invalid_argument, "A disc holds at most 126 menu pages and scripts");
    }
    if (pages.size() + 2 * project.scripts.size() + 1 > 128) {
        return fail(ErrorCode::invalid_argument,
                    "The menu pages and the scripts need more than the 128 commands of the root menu");
    }
    std::map<u64, u8> title_number;
    for (usize i = 0; i < project.titles.size(); ++i) {
        title_number[project.titles[i].id] = static_cast<u8>(i + 1);
    }
    for (usize i = 0; i < project.playlists.size(); ++i) {
        title_number[project.playlists[i].id] = static_cast<u8>(project.titles.size() + i + 1);
    }
    std::map<u64, std::vector<u16>> chapter_program;  // Title id: the program of each chapter.

    LinkContext base;
    base.script = [&](u64 id) {
        const auto it = script_pgcn.find(id);
        return it == script_pgcn.end() ? u16{0} : it->second;
    };
    base.pgcn = [&](u64 menu, u32 page) {
        const auto it = page_pgcn.find({menu, page});
        return it == page_pgcn.end() ? u16{0} : it->second;
    };
    base.ttn = [&](u64 id) {
        const auto it = title_number.find(id);
        return it == title_number.end() ? u8{0} : it->second;
    };
    base.pttn = [&](u64 title, u64 chapter) {
        const auto* t = project.find_title(title);
        if (t == nullptr) {
            return u16{0};
        }
        for (usize i = 0; i < t->chapters.size(); ++i) {
            if (t->chapters[i].id == chapter) {
                return static_cast<u16>(i + 1);
            }
        }
        return u16{0};
    };

    // Scan the menu pages and add their sub-pictures.
    std::vector<PlacedStream> menu_streams;
    u32 menu_sectors = 0;
    for (usize i = 0; i < pages.size(); ++i) {
        const auto& [menu, page] = pages[i];
        const auto it = std::find_if(input.pages.begin(), input.pages.end(), [&](const AuthorPage& p) {
            /// Compares the menu and the page.
            return p.menu == menu->id && p.page == page;
        });
        if (it == input.pages.end()) {
            return fail(ErrorCode::invalid_argument,
                        "The menu \"" + menu->name + "\" page " + std::to_string(page + 1) + " has no video");
        }
        PlacedStream s;
        auto bytes = read_file(it->stream);
        if (!bytes.ok()) {
            return bytes.error();
        }
        s.bytes = std::move(bytes).value();
        s.moving = it->moving;
        auto scan = scan_program_stream(s.bytes, frame);
        if (!scan.ok()) {
            return scan.error();
        }
        s.scan = std::move(scan).value();
        LinkContext context = base;
        context.self = static_cast<u16>(i + 2);
        const Menu* parent = parent_of(project, menu->id);
        context.parent = parent != nullptr ? base.pgcn(parent->id, 0) : context.self;
        context.previous_page = page > 0 ? base.pgcn(menu->id, page - 1) : 0;
        context.next_page = base.pgcn(menu->id, page + 1);
        s.page = page_highlight(project, *menu, page, context);
        s.page->highlight.start_pts = s.scan.first_pts;
        const auto unit = encode_subpicture(s.page->image, s.page->colors);
        insert_subpicture(s, subpicture_packs(unit, s.scan.first_pts, scr_after_nav(s), s.scan.mux_rate));
        s.vob_id = static_cast<u16>(i + 1);
        s.first_sector = menu_sectors;
        s.cell_first = {0};
        menu_sectors += s.scan.sectors;
        menu_streams.push_back(std::move(s));
    }

    // Scan the titles and make a cell at each chapter.
    std::vector<PlacedStream> title_streams;
    u32 title_sectors = 0;
    for (usize i = 0; i < project.titles.size(); ++i) {
        const auto& title = project.titles[i];
        const auto it = std::find_if(input.titles.begin(), input.titles.end(), [&](const AuthorTitle& t) {
            /// Compares the title id.
            return t.title == title.id;
        });
        if (it == input.titles.end()) {
            return fail(ErrorCode::invalid_argument, "The title \"" + title.name + "\" has no video");
        }
        PlacedStream s;
        s.file = it->stream;
        auto scan = scan_program_stream(s.file, frame, cancel);
        if (!scan.ok()) {
            return scan.error();
        }
        s.scan = std::move(scan).value();
        s.cell_first = chapter_cells(s.scan, title, frame, chapter_program[title.id]);
        s.vob_id = static_cast<u16>(i + 1);
        s.first_sector = title_sectors;
        title_sectors += s.scan.sectors;
        title_streams.push_back(std::move(s));
    }

    // The title set IFO.
    TitleSetIfo vts;
    vts.video = {ntsc, project.aspect == Aspect::widescreen};
    vts.menu_vob_sectors = menu_sectors;
    vts.title_vob_sectors = title_sectors;
    IfoPgc router;
    router.category = 0x83000000U;  // The entry PGC of the root menu.
    router.audio = false;
    // A script that a title or the first play runs: GPRM 1 names its PGC; clear it, then link.
    const auto script_lines = static_cast<u8>(project.scripts.size() + pages.size() + 2);
    for (usize i = 0; i < project.scripts.size(); ++i) {
        const u16 pgcn = script_pgcn[project.scripts[i].id];
        router.pre.push_back(
            vm::go_to_if(kScriptPgcRegister, vm::Compare::equal, pgcn, static_cast<u8>(script_lines + 2 * i)));
    }
    for (usize i = 0; i < pages.size(); ++i) {
        const auto pgcn = static_cast<u16>(i + 2);
        router.pre.push_back(vm::link_pgcn_if(kPageRegister, vm::Compare::equal, pgcn, pgcn));
    }
    router.pre.push_back(vm::link_pgcn(2));
    for (const auto& script : project.scripts) {
        router.pre.push_back(vm::set_gprm(kScriptPgcRegister, 0));
        router.pre.push_back(vm::link_pgcn(script_pgcn[script.id]));
    }
    vts.menu_pgcs.push_back(router);
    for (usize i = 0; i < pages.size(); ++i) {
        const auto& [menu, page] = pages[i];
        const auto& s = menu_streams[i];
        IfoPgc pgc;
        pgc.subpicture = true;
        pgc.palette = s.page->palette;
        pgc.pre.push_back(vm::set_gprm(kPageRegister, static_cast<u16>(i + 2)));
        LinkContext context = base;
        context.self = static_cast<u16>(i + 2);
        const Menu* parent = parent_of(project, menu->id);
        context.parent = parent != nullptr ? base.pgcn(parent->id, 0) : context.self;
        context.previous_page = page > 0 ? base.pgcn(menu->id, page - 1) : 0;
        context.next_page = base.pgcn(menu->id, page + 1);
        if (const auto* start = project.find_script(menu->start_script)) {
            const auto body = script_commands(start->commands, context, vm::break_commands(), 2);
            pgc.pre.insert(pgc.pre.end(), body.begin(), body.end());
        }
        const bool hold = menu->end_action.kind == LinkKind::loop || menu->end_action.kind == LinkKind::none;
        // A moving menu that loops plays again from its start; a still menu holds its picture.
        const bool replay = hold && s.moving && menu->end_action.kind == LinkKind::loop;
        const u8 still = replay ? 0
                         : hold ? 255
                                : static_cast<u8>(std::clamp<s64>(menu->timeout / kTicksPerSecond, 1, 254));
        if (!hold || replay) {
            pgc.post = menu_link_commands(menu->end_action, context);
        }
        pgc.programs = {1};
        pgc.cells = make_cells(s, frame, still);
        vts.menu_cells.push_back({s.vob_id, 1, pgc.cells.front().first_sector, pgc.cells.front().last_sector});
        for (const auto& u : s.scan.units) {
            vts.menu_vobus.push_back(s.first_sector + u.first_sector);
        }
        vts.menu_pgcs.push_back(std::move(pgc));
    }
    // A PGC of commands for each script, after the pages. Parent and calling menu go back through the router.
    LinkContext script_context = base;
    script_context.parent = 1;
    for (const auto& script : project.scripts) {
        IfoPgc pgc;
        pgc.audio = false;
        pgc.pre = script_commands(script.commands, script_context, vm::link_pgcn(1));
        vts.menu_pgcs.push_back(std::move(pgc));
    }

    // The time map step: 1 s, or more so that a map has at most 2048 entries.
    s64 longest = 0;
    for (const auto& s : title_streams) {
        longest = std::max(longest, s.scan.end_pts - s.scan.first_pts);
    }
    vts.time_unit = static_cast<u8>(std::clamp<s64>(longest / kTicksPerSecond / 2048 + 1, 1, 255));
    std::vector<std::vector<IfoCell>> title_cells;
    for (usize i = 0; i < project.titles.size(); ++i) {
        const auto& title = project.titles[i];
        const auto& s = title_streams[i];
        IfoPgc pgc;
        pgc.category = (0x80U | static_cast<u32>(i + 1)) << 24;
        pgc.cells = make_cells(s, frame, 0);
        for (u8 c = 1; c <= pgc.cells.size(); ++c) {
            pgc.programs.push_back(c);
        }
        pgc.post = title_end_commands(title.end_action, base);
        std::vector<std::array<u16, 2>> chapters;
        for (const u16 program : chapter_program[title.id]) {
            chapters.push_back({static_cast<u16>(i + 1), program});
        }
        vts.chapters.push_back(std::move(chapters));
        for (const auto& c : pgc.cells) {
            vts.title_cells.push_back({c.vob_id, c.cell_id, c.first_sector, c.last_sector});
        }
        for (const auto& u : s.scan.units) {
            vts.title_vobus.push_back(s.first_sector + u.first_sector);
        }
        std::vector<u32> map;
        for (s64 t = vts.time_unit * kTicksPerSecond; t < s.scan.end_pts - s.scan.first_pts;
             t += vts.time_unit * kTicksPerSecond) {
            usize j = 0;
            while (j + 1 < s.scan.units.size() && s.scan.units[j + 1].start_pts - s.scan.first_pts <= t) {
                ++j;
            }
            map.push_back(s.first_sector + s.scan.units[j].first_sector);
        }
        vts.time_maps.push_back(std::move(map));
        title_cells.push_back(pgc.cells);
        vts.title_pgcs.push_back(std::move(pgc));
    }
    for (usize i = 0; i < project.playlists.size(); ++i) {
        const auto& playlist = project.playlists[i];
        IfoPgc pgc;
        pgc.category = (0x80U | static_cast<u32>(project.titles.size() + i + 1)) << 24;
        std::vector<std::array<u16, 2>> chapters;
        for (const u64 id : playlist.titles) {
            const auto it = title_number.find(id);
            if (it == title_number.end() || it->second > project.titles.size()) {
                continue;
            }
            pgc.programs.push_back(static_cast<u8>(pgc.cells.size() + 1));
            chapters.push_back({static_cast<u16>(vts.title_pgcs.size() + 1), static_cast<u16>(pgc.programs.size())});
            for (auto c : title_cells[it->second - 1]) {
                c.still = 0;
                pgc.cells.push_back(c);
            }
        }
        if (pgc.cells.empty()) {
            return fail(ErrorCode::invalid_argument, "The playlist \"" + playlist.name + "\" has no titles");
        }
        pgc.post = title_end_commands(playlist.end_action, base);
        vts.chapters.push_back(std::move(chapters));
        vts.time_maps.emplace_back();
        vts.title_pgcs.push_back(std::move(pgc));
    }
    if (vts.title_pgcs.empty()) {
        return fail(ErrorCode::invalid_argument, "The project has no titles");
    }
    const auto vts_ifo = write_title_set_ifo(vts);

    // The video manager: the first play and the title table.
    VideoManagerIfo vmg;
    vmg.video = vts.video;
    vmg.first_play.audio = false;
    const Link& first = project.first_play;
    switch (first.kind) {
        case LinkKind::title:
        case LinkKind::chapter:
        case LinkKind::playlist: {
            const u8 ttn = base.ttn(first.target);
            if (ttn != 0) {
                vmg.first_play.pre.push_back(vm::jump_tt(ttn));
                break;
            }
            [[fallthrough]];
        }
        default: {
            const u16 pgcn = first.kind == LinkKind::menu ? base.pgcn(first.target, first.page) : 0;
            vmg.first_play.pre.push_back(vm::set_gprm(kPageRegister, pgcn));
            if (first.kind == LinkKind::script) {
                vmg.first_play.pre.push_back(vm::set_gprm(kScriptPgcRegister, base.script(first.target)));
            }
            vmg.first_play.pre.push_back(vm::jump_ss_vtsm(1, 1, vm::MenuId::root));
            break;
        }
    }
    for (usize i = 0; i < vts.title_pgcs.size(); ++i) {
        IfoTitle t;
        t.chapters = static_cast<u16>(std::max<usize>(1, vts.chapters[i].size()));
        t.title_set_title = static_cast<u8>(i + 1);
        vmg.titles.push_back(t);
    }
    // The title set starts after VIDEO_TS.IFO and VIDEO_TS.BUP.
    const u32 vmg_sectors = 2 * ifo_sectors(write_video_manager_ifo(vmg, {vts_ifo}));
    for (auto& t : vmg.titles) {
        t.title_set_sector = vmg_sectors;
    }
    const auto vmg_ifo = write_video_manager_ifo(vmg, {vts_ifo});

    // Write the files.
    std::error_code ec;
    const auto video_ts = folder / "VIDEO_TS";
    std::filesystem::create_directories(video_ts, ec);
    std::filesystem::create_directories(folder / "AUDIO_TS", ec);
    if (ec) {
        return fail(ErrorCode::io, "The folder " + video_ts.string() + " could not be made: " + ec.message());
    }
    AuthorReport report;
    report.menu_pgcs = vts.menu_pgcs.size();
    report.title_pgcs = vts.title_pgcs.size();
    const u64 total = 2ULL * (ifo_sectors(vmg_ifo) + ifo_sectors(vts_ifo)) + menu_sectors + title_sectors;
    u64 done = 0;
    /// Adds sectors to the progress and checks the cancel flag.
    auto step = [&](u64 sectors) -> Result<void> {
        done += sectors;
        if (progress && (done % 512 == 0 || done == total)) {
            progress(done, total);
        }
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The authoring was stopped");
        }
        return {};
    };
    for (const auto& [name, bytes] : {std::pair<const char*, const std::vector<u8>*>{"VIDEO_TS.IFO", &vmg_ifo},
                                      {"VIDEO_TS.BUP", &vmg_ifo},
                                      {"VTS_01_0.IFO", &vts_ifo}}) {
        if (auto r = write_file(video_ts / name, *bytes); !r.ok()) {
            return r.error();
        }
        report.files.push_back(video_ts / name);
        if (auto r = step(ifo_sectors(*bytes)); !r.ok()) {
            return r.error();
        }
    }
    if (menu_sectors > 0) {
        VobWriter menus(video_ts, 0, false);
        for (auto& s : menu_streams) {
            NavFiller filler(s, ntsc);
            for (u32 k = 0; k < s.scan.sectors; ++k) {
                u8* p = s.bytes.data() + static_cast<usize>(k) * kSectorSize;
                if (auto r = filler.sector(p, k); !r.ok()) {
                    return r.error();
                }
                if (auto r = menus.write(p); !r.ok()) {
                    return r.error();
                }
                if (auto r = step(1); !r.ok()) {
                    return r.error();
                }
            }
        }
        if (auto r = menus.close(); !r.ok()) {
            return r.error();
        }
        report.files.insert(report.files.end(), menus.files().begin(), menus.files().end());
    }
    VobWriter titles(video_ts, 1, true);
    std::vector<u8> block(kSectorSize);
    for (auto& s : title_streams) {
        std::ifstream in(s.file, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::not_found, "The stream " + s.file.string() + " could not be opened");
        }
        NavFiller filler(s, ntsc);
        for (u32 k = 0; k < s.scan.sectors; ++k) {
            in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(kSectorSize));
            if (in.gcount() != static_cast<std::streamsize>(kSectorSize)) {
                return fail(ErrorCode::io, "The stream " + s.file.string() + " changed during the authoring");
            }
            if (auto r = filler.sector(block.data(), k); !r.ok()) {
                return r.error();
            }
            if (auto r = titles.write(block.data()); !r.ok()) {
                return r.error();
            }
            if (auto r = step(1); !r.ok()) {
                return r.error();
            }
        }
    }
    if (auto r = titles.close(); !r.ok()) {
        return r.error();
    }
    report.files.insert(report.files.end(), titles.files().begin(), titles.files().end());
    if (auto r = write_file(video_ts / "VTS_01_0.BUP", vts_ifo); !r.ok()) {
        return r.error();
    }
    report.files.push_back(video_ts / "VTS_01_0.BUP");
    if (auto r = step(ifo_sectors(vts_ifo)); !r.ok()) {
        return r.error();
    }
    report.sectors = total;
    return report;
}

}  // namespace dc::dvd

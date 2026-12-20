// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/check.hpp>

#include <algorithm>
#include <cstdio>
#include <set>

namespace dc::dvd {
namespace {

/// Gives a time in seconds with two decimals, for example "0.50 s".
std::string seconds(s64 ticks) {
    char text[32];
    std::snprintf(text, sizeof text, "%.2f s", static_cast<double>(ticks) / static_cast<double>(kTicksPerSecond));
    return text;
}

/// Collects the issues of one check run.
class Checker {
public:
    /// Keeps the project.
    explicit Checker(const Project& project) : p_(project) {}

    /// Runs all checks and gives the issues.
    std::vector<Issue> run() {
        check_project();
        for (const auto& m : p_.menus) {
            check_menu(m);
        }
        for (const auto& t : p_.titles) {
            check_title(t);
        }
        for (const auto& pl : p_.playlists) {
            check_playlist(pl);
        }
        for (const auto& sc : p_.scripts) {
            check_script(sc);
        }
        return std::move(issues_);
    }

private:
    /// Adds an issue.
    void add(Severity severity, u64 part, u64 item, std::string message) {
        issues_.push_back({severity, part, item, std::move(message)});
    }

    /// Checks a link of a part: the target must exist.
    void check_link(const Link& link, u64 part, u64 item, const std::string& what) {
        if (!p_.link_valid(link)) {
            add(Severity::error, part, item, what + " links to a part that is not in the project");
        }
    }

    /// Checks the parts, the ids and the first play.
    void check_project() {
        if (p_.menus.empty() && p_.titles.empty()) {
            add(Severity::error, 0, 0, "The project has no menu and no title");
        }
        if (p_.titles.size() + p_.playlists.size() > kMaxTitles) {
            add(Severity::error, 0, 0,
                "The project has " + std::to_string(p_.titles.size() + p_.playlists.size()) +
                    " titles and playlists; a disc holds at most 99");
        }
        check_link(p_.first_play, 0, 0, "The first play");
        if (p_.first_play.kind == LinkKind::none && p_.menus.empty() && !p_.titles.empty()) {
            add(Severity::warning, 0, 0, "The disc has no menu and no first play: the player waits for the user");
        }
        std::set<u64> ids;
        /// Notes an id and reports one that is used twice or that is not below next_id.
        auto note = [this, &ids](u64 id, u64 part) {
            if (id == 0 || !ids.insert(id).second || id >= p_.next_id) {
                add(Severity::error, part, id == part ? 0 : id, "The id " + std::to_string(id) + " is not unique");
            }
        };
        for (const auto& m : p_.menus) {
            note(m.id, m.id);
            for (const auto& page : m.pages) {
                for (const auto& item : page.items) {
                    note(item.id, m.id);
                }
            }
        }
        for (const auto& t : p_.titles) {
            note(t.id, t.id);
            for (const auto& c : t.chapters) {
                note(c.id, t.id);
            }
        }
        for (const auto& pl : p_.playlists) {
            note(pl.id, pl.id);
        }
        for (const auto& sc : p_.scripts) {
            note(sc.id, sc.id);
        }
    }

    /// Checks the pages, the items, the colour sets and the end action of a menu.
    void check_menu(const Menu& m) {
        const std::string name = "The menu \"" + m.name + "\"";
        if (m.pages.empty()) {
            add(Severity::error, m.id, 0, name + " has no page");
        }
        if (m.length < 0 || m.timeout < 0) {
            add(Severity::error, m.id, 0, name + " has a negative length or timeout");
        }
        for (const auto& set : {m.colors.selected, m.colors.activated, m.colors.inactive}) {
            if (set && *set >= kColorSets) {
                add(Severity::error, m.id, 0, name + " uses a colour set that is not 1 to 4");
            }
        }
        check_link(m.end_action, m.id, 0, "The end action of " + name);
        if (m.start_script != 0 && p_.find_script(m.start_script) == nullptr) {
            add(Severity::error, m.id, 0, "The start script of " + name + " is not in the project");
        }
        const Rect title_safe = safe_area(kTitleSafe);
        const Rect action_safe = safe_area(kActionSafe);
        const usize limit = max_buttons(p_.aspect);
        for (usize page_index = 0; page_index < m.pages.size(); ++page_index) {
            const auto& page = m.pages[page_index];
            const std::string where = name + ", page " + std::to_string(page_index + 1);
            std::set<u64> buttons;
            for (const auto& item : page.items) {
                if (item.button() != nullptr) {
                    buttons.insert(item.id);
                }
            }
            if (buttons.size() > limit) {
                add(Severity::error, m.id, 0,
                    where + " has " + std::to_string(buttons.size()) + " buttons; at most " + std::to_string(limit) +
                        " fit on a " + (p_.aspect == Aspect::widescreen ? "widescreen" : "4:3") + " page");
            }
            for (const auto& item : page.items) {
                if (!item.rect.valid()) {
                    add(Severity::error, m.id, item.id, where + ": an item is not inside the frame");
                    continue;
                }
                if (const auto* text = std::get_if<TextItem>(&item.content)) {
                    if (!item.rect.inside(title_safe)) {
                        add(Severity::warning, m.id, item.id,
                            where + ": the text \"" + text->text + "\" is outside the title safe area");
                    }
                } else if (const auto* picture = std::get_if<PictureItem>(&item.content)) {
                    if (picture->path.empty()) {
                        add(Severity::error, m.id, item.id, where + ": a picture has no file");
                    }
                } else if (const auto* b = item.button()) {
                    check_button(m, page_index, item, *b, buttons, where, action_safe);
                }
            }
        }
    }

    /// Checks one button: its place, its link and its neighbours.
    void check_button(const Menu& m, usize page_index, const MenuItem& item, const ButtonItem& b,
                      const std::set<u64>& buttons, const std::string& where, const Rect& action_safe) {
        const std::string what = where + ": the button \"" + b.label + "\"";
        if (!item.rect.inside(action_safe)) {
            add(Severity::warning, m.id, item.id, what + " is outside the action safe area");
        }
        check_link(b.link, m.id, item.id, what);
        if (b.link.kind == LinkKind::previous_page && page_index == 0) {
            add(Severity::warning, m.id, item.id, what + " goes to the page before the first page");
        }
        if (b.link.kind == LinkKind::next_page && page_index + 1 >= m.pages.size()) {
            add(Severity::warning, m.id, item.id, what + " goes to the page after the last page");
        }
        for (const u64 n : b.neighbours) {
            if (n != 0 && !buttons.contains(n)) {
                add(Severity::error, m.id, item.id, what + " has a neighbour that is not a button of the page");
            }
        }
    }

    /// Checks the clips, the chapters and the end action of a title.
    void check_title(const Title& t) {
        const std::string name = "The title \"" + t.name + "\"";
        if (t.clips.empty()) {
            add(Severity::error, t.id, 0, name + " has no video and no picture");
        }
        bool known_length = true;
        s64 length = 0;
        for (const auto& c : t.clips) {
            if (c.path.empty()) {
                add(Severity::error, t.id, 0, name + " has a part without a file");
            }
            if (c.kind == ClipKind::video) {
                if (c.in < 0 || (c.out != 0 && c.out <= c.in)) {
                    add(Severity::error, t.id, 0, name + ": the clip " + c.path + " ends before it starts");
                }
                known_length = false;
            } else {
                const s64 d = c.duration > 0 ? c.duration : t.slide_time;
                if (d <= 0) {
                    add(Severity::error, t.id, 0, name + ": the picture " + c.path + " has no time on screen");
                }
                length += d;
            }
        }
        if (t.chapters.size() > kMaxChapters) {
            add(Severity::error, t.id, 0,
                name + " has " + std::to_string(t.chapters.size()) + " chapters; a title holds at most 99");
        }
        for (usize i = 0; i < t.chapters.size(); ++i) {
            const auto& c = t.chapters[i];
            if (c.time < 0 || (known_length && !t.clips.empty() && c.time >= length)) {
                add(Severity::error, t.id, c.id, name + ": chapter " + std::to_string(i + 1) + " is outside the title");
            }
            if (i > 0) {
                const s64 gap = c.time - t.chapters[i - 1].time;
                if (gap < kMinChapterGap) {
                    add(Severity::error, t.id, c.id,
                        name + ": chapter " + std::to_string(i + 1) + " is " + seconds(gap) + " after chapter " +
                            std::to_string(i) + "; chapters must be at least 1 s apart");
                }
            }
        }
        check_link(t.end_action, t.id, 0, "The end action of " + name);
    }

    /// Checks the titles and the end action of a playlist.
    void check_playlist(const Playlist& pl) {
        const std::string name = "The playlist \"" + pl.name + "\"";
        if (pl.titles.empty()) {
            add(Severity::warning, pl.id, 0, name + " has no title");
        }
        for (const u64 id : pl.titles) {
            if (p_.find_title(id) == nullptr) {
                add(Severity::error, pl.id, 0, name + " has a title that is not in the project");
            }
        }
        check_link(pl.end_action, pl.id, 0, "The end action of " + name);
    }

    /// Checks a value of a script command: the register numbers.
    void check_operand(const Operand& o, u64 script, const std::string& where) {
        if (o.kind == OperandKind::reg && o.value >= kScriptRegisters) {
            add(Severity::error, script, 0,
                where + " uses r" + std::to_string(o.value) + "; the registers are r0 to r13");
        }
        if (o.kind == OperandKind::system && o.value > kMaxSystemRegister) {
            add(Severity::error, script, 0,
                where + " reads s" + std::to_string(o.value) + "; the system registers are s0 to s23");
        }
    }

    /// Checks the commands of a script: the registers, the values, the links and the length.
    void check_script(const Script& sc) {
        const std::string name = "The script \"" + sc.name + "\"";
        if (sc.commands.size() > kMaxScriptCommands) {
            add(Severity::error, sc.id, 0,
                name + " has " + std::to_string(sc.commands.size()) + " commands; a script holds at most " +
                    std::to_string(kMaxScriptCommands));
        }
        for (usize i = 0; i < sc.commands.size(); ++i) {
            const std::string where = name + ", line " + std::to_string(i + 1);
            if (const auto* a = std::get_if<AssignCommand>(&sc.commands[i])) {
                check_operand({OperandKind::reg, a->reg}, sc.id, where);
                check_operand(a->value, sc.id, where);
                const bool by_zero = a->value.kind == OperandKind::value && a->value.value == 0;
                if (by_zero && (a->op == AssignOp::divide || a->op == AssignOp::modulo || a->op == AssignOp::random)) {
                    add(Severity::error, sc.id, 0, where + " divides by 0 or asks for a random number up to 0");
                }
                continue;
            }
            const auto& j = std::get<JumpCommand>(sc.commands[i]);
            if (j.when) {
                check_operand(j.when->left, sc.id, where);
                check_operand(j.when->right, sc.id, where);
                if (j.when->left.kind == OperandKind::value) {
                    add(Severity::error, sc.id, 0, where + " compares a number, not a register");
                }
            }
            check_link(j.link, sc.id, 0, where);
            const auto k = j.link.kind;
            if (k == LinkKind::previous_page || k == LinkKind::next_page || k == LinkKind::loop) {
                add(Severity::error, sc.id, 0, where + " goes to a page or loops; a script has no page of its own");
            }
            if (k == LinkKind::script && j.link.target == sc.id && !j.when) {
                add(Severity::warning, sc.id, 0, where + " runs its own script again and never stops");
            }
        }
    }

    const Project& p_;
    std::vector<Issue> issues_;
};

}  // namespace

/// 36 for 4:3 and 18 for 16:9.
usize max_buttons(Aspect aspect) noexcept {
    return aspect == Aspect::widescreen ? kMaxButtonsWidescreen : kMaxButtonsStandard;
}

/// Runs a Checker.
std::vector<Issue> check_project(const Project& project) {
    return Checker(project).run();
}

/// Looks for an issue with the error severity.
bool has_errors(const std::vector<Issue>& issues) noexcept {
    return std::any_of(issues.begin(), issues.end(), [](const Issue& i) {
        /// Tells if one issue is an error.
        return i.severity == Severity::error;
    });
}

}  // namespace dc::dvd

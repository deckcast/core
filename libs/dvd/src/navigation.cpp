// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/navigation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace dc::dvd {
namespace {

/// Finds an item of a page by its id, or gives nullptr.
const MenuItem* find_item(const MenuPage& page, u64 id) {
    const auto it = std::find_if(page.items.begin(), page.items.end(), [id](const MenuItem& item) {
        /// Compares the id of one item.
        return item.id == id;
    });
    return it == page.items.end() ? nullptr : &*it;
}

/// The distance under which two centres are on the same line. x87 math (32-bit x86) keeps more precision in
/// registers than in memory, so two equal centres can differ by a tiny amount.
constexpr double kSameLine = 1e-9;

/// Gives the index of a direction in ButtonItem::neighbours.
usize direction_index(Direction d) {
    return static_cast<usize>(d);
}

}  // namespace

/// Keeps the items that are buttons.
std::vector<u64> page_buttons(const MenuPage& page) {
    std::vector<u64> out;
    for (const auto& item : page.items) {
        if (item.button() != nullptr) {
            out.push_back(item.id);
        }
    }
    return out;
}

/// Uses the named neighbour, else scores each button in the direction by its distance along plus two times its
/// distance across.
u64 next_button(const MenuPage& page, u64 from, Direction direction) {
    const auto buttons = page_buttons(page);
    const auto* start = find_item(page, from);
    if (start == nullptr || start->button() == nullptr) {
        return buttons.empty() ? 0 : buttons.front();
    }
    if (const u64 named = start->button()->neighbours[direction_index(direction)];
        named != 0 && find_item(page, named) != nullptr && find_item(page, named)->button() != nullptr) {
        return named;
    }
    const double cx = (start->rect.left + start->rect.right) / 2.0;
    const double cy = (start->rect.top + start->rect.bottom) / 2.0;
    u64 best = 0;
    double best_score = std::numeric_limits<double>::max();
    for (const u64 id : buttons) {
        if (id == from) {
            continue;
        }
        const auto& r = find_item(page, id)->rect;
        const double dx = (r.left + r.right) / 2.0 - cx;
        const double dy = (r.top + r.bottom) / 2.0 - cy;
        double along = 0.0;
        double across = 0.0;
        switch (direction) {
            case Direction::up:
                along = -dy;
                across = std::abs(dx);
                break;
            case Direction::down:
                along = dy;
                across = std::abs(dx);
                break;
            case Direction::left:
                along = -dx;
                across = std::abs(dy);
                break;
            case Direction::right:
                along = dx;
                across = std::abs(dy);
                break;
        }
        if (along <= kSameLine) {
            continue;
        }
        const double score = along + 2.0 * across;
        if (score < best_score) {
            best_score = score;
            best = id;
        }
    }
    return best;
}

/// Follows the first play, else shows the first menu, else plays the first title.
void Player::start() {
    history_.clear();
    state_ = {};
    registers_ = {};
    last_menu_ = 0;
    last_page_ = 0;
    depth_ = 0;
    random_.seed(1);
    if (project_->first_play.kind != LinkKind::none && project_->link_valid(project_->first_play)) {
        follow(project_->first_play);
    } else if (!project_->menus.empty()) {
        show_menu(project_->menus.front().id, 0);
    } else if (!project_->titles.empty()) {
        play_title(project_->titles.front().id, 0);
    }
}

/// Moves to the next button in the direction, if there is one.
void Player::press(Direction direction) {
    if (state_.mode != PlayerMode::menu || state_.activated) {
        return;
    }
    idle_ = 0;
    const auto* menu = project_->find_menu(state_.menu);
    if (menu == nullptr || state_.page >= menu->pages.size()) {
        return;
    }
    if (const u64 next = next_button(menu->pages[state_.page], state_.selected, direction); next != 0) {
        state_.selected = next;
    }
}

/// Selects the button when it is on the shown page.
void Player::select(u64 button) {
    if (state_.mode != PlayerMode::menu || state_.activated) {
        return;
    }
    const auto* menu = project_->find_menu(state_.menu);
    if (menu == nullptr || state_.page >= menu->pages.size()) {
        return;
    }
    const auto* item = find_item(menu->pages[state_.page], button);
    if (item != nullptr && item->button() != nullptr) {
        state_.selected = button;
        idle_ = 0;
    }
}

/// Starts the activated time of the selected button.
void Player::activate() {
    if (state_.mode != PlayerMode::menu || state_.selected == 0 || state_.activated) {
        return;
    }
    state_.activated = true;
    activated_for_ = 0;
    idle_ = 0;
}

/// Goes up one menu from a menu, or to the first menu from a title.
void Player::menu_key() {
    if (state_.mode == PlayerMode::menu) {
        if (const u64 parent = parent_of(state_.menu); parent != 0) {
            show_menu(parent, 0);
        }
    } else if (!project_->menus.empty()) {
        show_menu(project_->menus.front().id, 0);
    }
}

/// Runs the activated time, the menu end and the timeout, and the title end.
void Player::advance(s64 ticks, s64 length) {
    if (state_.mode == PlayerMode::stopped || ticks <= 0) {
        return;
    }
    state_.time += ticks;
    if (state_.mode == PlayerMode::title) {
        if (length > 0 && state_.time >= length) {
            end_of_title();
        }
        return;
    }
    if (state_.activated) {
        activated_for_ += ticks;
        if (activated_for_ >= kActivatedTime) {
            const auto* menu = project_->find_menu(state_.menu);
            const auto* item = menu == nullptr || state_.page >= menu->pages.size()
                                   ? nullptr
                                   : find_item(menu->pages[state_.page], state_.selected);
            state_.activated = false;
            if (item != nullptr && item->button() != nullptr) {
                follow(item->button()->link);
            }
        }
        return;
    }
    const auto* menu = project_->find_menu(state_.menu);
    if (menu == nullptr) {
        return;
    }
    idle_ += ticks;
    if (menu->end_action.kind == LinkKind::loop) {
        if (length > 0 && state_.time >= length) {
            state_.time %= length;
        }
        return;
    }
    if (menu->end_action.kind == LinkKind::stop) {
        if (length > 0 && state_.time >= length) {
            state_.time = length;  // Stop holds the last frame of the menu.
        }
        return;
    }
    if ((length > 0 && state_.time >= length) || idle_ >= menu->timeout) {
        if (length > 0 && state_.time >= length && idle_ < menu->timeout) {
            state_.time = length;  // Hold the last frame until the timeout.
            return;
        }
        follow(menu->end_action);
    }
}

/// Runs the end action of the title, or the next title of the playlist.
void Player::end_of_title() {
    if (state_.mode != PlayerMode::title) {
        return;
    }
    if (state_.playlist != 0) {
        const auto* pl = project_->find_playlist(state_.playlist);
        if (pl != nullptr && state_.playlist_index + 1 < pl->titles.size()) {
            const u64 list = state_.playlist;
            const usize next = state_.playlist_index + 1;
            play_title(pl->titles[next], 0);
            state_.playlist = list;
            state_.playlist_index = next;
            return;
        }
        if (pl != nullptr) {
            state_.playlist = 0;
            follow(pl->end_action);
            return;
        }
    }
    const auto* t = project_->find_title(state_.title);
    if (t == nullptr) {
        state_ = {};
        return;
    }
    const Link end = t->end_action;
    if (end.kind == LinkKind::loop) {
        state_.time = 0;
        return;
    }
    follow(end);
}

/// Changes the state for each kind of link.
void Player::follow(const Link& link) {
    if (!project_->link_valid(link)) {
        return;
    }
    switch (link.kind) {
        case LinkKind::none: break;
        case LinkKind::menu: show_menu(link.target, link.page); break;
        case LinkKind::title: play_title(link.target, 0); break;
        case LinkKind::chapter: {
            const auto* t = project_->find_title(link.target);
            const auto it = std::find_if(t->chapters.begin(), t->chapters.end(), [&link](const Chapter& c) {
                /// Compares the id of one chapter.
                return c.id == link.chapter;
            });
            play_title(link.target, it->time);
            break;
        }
        case LinkKind::playlist: {
            const auto* pl = project_->find_playlist(link.target);
            if (pl->titles.empty()) {
                follow(pl->end_action);
                break;
            }
            play_title(pl->titles.front(), 0);
            state_.playlist = pl->id;
            state_.playlist_index = 0;
            break;
        }
        case LinkKind::parent_menu:
            if (state_.mode == PlayerMode::menu) {
                if (const u64 parent = parent_of(state_.menu); parent != 0) {
                    show_menu(parent, 0);
                }
            } else {
                menu_key();
            }
            break;
        case LinkKind::previous_page:
            if (state_.mode == PlayerMode::menu && state_.page > 0) {
                show_menu(state_.menu, state_.page - 1);
            }
            break;
        case LinkKind::next_page:
            if (state_.mode == PlayerMode::menu) {
                const auto* menu = project_->find_menu(state_.menu);
                if (menu != nullptr && state_.page + 1 < menu->pages.size()) {
                    show_menu(state_.menu, state_.page + 1);
                }
            }
            break;
        case LinkKind::calling_menu:
            if (!history_.empty()) {
                const u64 menu = history_.back();
                history_.pop_back();
                state_.mode = PlayerMode::stopped;  // Going back does not add to the history.
                show_menu(menu, 0);
            } else if (!project_->menus.empty()) {
                show_menu(project_->menus.front().id, 0);
            } else {
                state_ = {};
            }
            break;
        case LinkKind::loop:
            state_.time = 0;
            idle_ = 0;
            break;
        case LinkKind::stop: state_ = {}; break;
        case LinkKind::script: run_script(link.target, false); break;
    }
}

/// The deepest chain of scripts and start scripts that the preview follows before it stops (a loop on the disc).
constexpr int kMaxScriptDepth = 64;

/// Runs each command in order; a jump whose condition holds ends the script.
void Player::run_script(u64 script, bool start) {
    const auto* sc = project_->find_script(script);
    if (sc == nullptr) {
        return;
    }
    if (depth_ >= kMaxScriptDepth) {
        state_ = {};  // The scripts call each other without end: stop, as a player that hangs.
        return;
    }
    ++depth_;
    for (const auto& command : sc->commands) {
        if (const auto* a = std::get_if<AssignCommand>(&command)) {
            if (a->reg >= kScriptRegisters) {
                continue;
            }
            auto& r = registers_[a->reg];
            const u32 v = value_of(a->value);
            switch (a->op) {
                case AssignOp::set: r = static_cast<u16>(v); break;
                case AssignOp::add: r = static_cast<u16>(r + v); break;
                case AssignOp::subtract: r = static_cast<u16>(r - v); break;
                case AssignOp::multiply: r = static_cast<u16>(r * v); break;
                case AssignOp::divide: r = v == 0 ? r : static_cast<u16>(r / v); break;
                case AssignOp::modulo: r = v == 0 ? r : static_cast<u16>(r % v); break;
                case AssignOp::bit_and: r = static_cast<u16>(r & v); break;
                case AssignOp::bit_or: r = static_cast<u16>(r | v); break;
                case AssignOp::bit_xor: r = static_cast<u16>(r ^ v); break;
                case AssignOp::random:
                    r = v == 0 ? r : static_cast<u16>(std::uniform_int_distribution<u32>(1, v)(random_));
                    break;
            }
            continue;
        }
        const auto& jump = std::get<JumpCommand>(command);
        if (!jump.when || holds(*jump.when)) {
            follow(jump.link);
            --depth_;
            return;
        }
    }
    if (!start) {
        // Back to the last menu page (on the disc: the router of the root menu and GPRM 0).
        const auto* menu = project_->find_menu(last_menu_);
        if (menu != nullptr && last_page_ < menu->pages.size()) {
            show_menu(last_menu_, last_page_);
        } else if (!project_->menus.empty()) {
            show_menu(project_->menus.front().id, 0);
        }
    }
    --depth_;
}

/// Reads a number, a script register or a system register.
u16 Player::value_of(const Operand& operand) const {
    switch (operand.kind) {
        case OperandKind::value: return operand.value;
        case OperandKind::reg: return operand.value < kScriptRegisters ? registers_[operand.value] : u16{0};
        case OperandKind::system: return operand.value <= 0xFF ? system_register(static_cast<u8>(operand.value)) : 0;
    }
    return 0;
}

/// Compares the two values.
bool Player::holds(const Condition& c) const {
    const u16 a = value_of(c.left);
    const u16 b = value_of(c.right);
    switch (c.compare) {
        case CompareOp::equal: return a == b;
        case CompareOp::not_equal: return a != b;
        case CompareOp::greater_eq: return a >= b;
        case CompareOp::greater: return a > b;
        case CompareOp::less_eq: return a <= b;
        case CompareOp::less: return a < b;
        case CompareOp::bit_and: return (a & b) != 0;
    }
    return false;
}

/// Gives the title number, the chapter and the selected button from the state.
u16 Player::system_register(u8 number) const {
    switch (number) {
        case 4: {
            if (state_.mode != PlayerMode::title) {
                return 0;
            }
            const u64 id = state_.playlist != 0 ? state_.playlist : state_.title;
            for (usize i = 0; i < project_->titles.size(); ++i) {
                if (project_->titles[i].id == id) {
                    return static_cast<u16>(i + 1);
                }
            }
            for (usize i = 0; i < project_->playlists.size(); ++i) {
                if (project_->playlists[i].id == id) {
                    return static_cast<u16>(project_->titles.size() + i + 1);
                }
            }
            return 0;
        }
        case 7: {
            const auto* t = state_.mode == PlayerMode::title ? project_->find_title(state_.title) : nullptr;
            if (t == nullptr) {
                return 0;
            }
            u16 chapter = 1;
            for (usize i = 0; i < t->chapters.size(); ++i) {
                if (t->chapters[i].time <= state_.time) {
                    chapter = static_cast<u16>(i + 1);
                }
            }
            return chapter;
        }
        case 8: {
            const auto* menu = state_.mode == PlayerMode::menu ? project_->find_menu(state_.menu) : nullptr;
            if (menu == nullptr || state_.page >= menu->pages.size()) {
                return 0;
            }
            const auto ids = page_buttons(menu->pages[state_.page]);
            const auto it = std::find(ids.begin(), ids.end(), state_.selected);
            return it == ids.end() ? u16{0} : static_cast<u16>((it - ids.begin() + 1) * 1024);
        }
        default: return 0;
    }
}

/// Notes the menu that was shown before, then shows the page with its first button selected.
void Player::show_menu(u64 menu, u32 page) {
    const auto* m = project_->find_menu(menu);
    if (m == nullptr || page >= m->pages.size()) {
        return;
    }
    if (state_.mode == PlayerMode::menu && state_.menu != menu) {
        history_.push_back(state_.menu);
    }
    const auto buttons = page_buttons(m->pages[page]);
    state_ = {};
    state_.mode = PlayerMode::menu;
    state_.menu = menu;
    state_.page = page;
    state_.selected = buttons.empty() ? 0 : buttons.front();
    idle_ = 0;
    last_menu_ = menu;
    last_page_ = page;
    if (m->start_script != 0) {
        run_script(m->start_script, true);
    }
}

/// Notes the shown menu as the calling menu, then plays the title.
void Player::play_title(u64 title, s64 time) {
    if (state_.mode == PlayerMode::menu) {
        history_.push_back(state_.menu);
    }
    state_ = {};
    state_.mode = PlayerMode::title;
    state_.title = title;
    state_.time = time;
}

/// Searches the buttons of all menus for a menu link to the menu.
u64 Player::parent_of(u64 menu) const {
    for (const auto& m : project_->menus) {
        if (m.id == menu) {
            continue;
        }
        for (const auto& page : m.pages) {
            for (const auto& item : page.items) {
                const auto* b = item.button();
                if (b != nullptr && b->link.kind == LinkKind::menu && b->link.target == menu) {
                    return m.id;
                }
            }
        }
    }
    return 0;
}

}  // namespace dc::dvd

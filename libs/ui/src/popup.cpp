// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/popup.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/text_wrap.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

constexpr f32 menu_padding = 6;     ///< Space between the menu frame and the items.
constexpr f32 menu_radius = 8;      ///< Corner radius of a menu.
constexpr f32 item_padding_x = 10;  ///< Space on the left and right of an item text.
constexpr f32 check_width = 22;     ///< Width of the check mark column, when an item has a check.
constexpr f32 shortcut_gap = 28;    ///< Smallest space between an item text and its shortcut.
constexpr f32 arrow_width = 16;     ///< Width of the submenu arrow.
constexpr f32 separator_height = 9;
constexpr f32 min_menu_width = 180;
constexpr f32 tooltip_arrow = 6;        ///< Height of the tooltip arrow.
constexpr f32 tooltip_max_width = 280;  ///< Width of the tooltip text, after which it wraps.

/// Gives the height of a menu item.
f32 item_height(const Theme& t) noexcept {
    return std::round(t.metrics.body_size * 1.2f + 12);
}

/// Gives the background of menus and dialogs: a raised control color in dark mode, and white in light mode.
Color popup_fill(const Theme& t) noexcept {
    return t.mode == Mode::dark ? t.colors.control : t.colors.surface;
}

/// Gives the text style of menu items, menu titles and drop-down options.
TextStyle item_style(const Theme& t) noexcept {
    return {t.metrics.body_size, 400};
}

}  // namespace

// --- Tooltip ----------------------------------------------------------------------------

/// Makes a tooltip with a text.
Tooltip::Tooltip(std::string text, const Rect& anchor) : text_(std::move(text)), anchor_(anchor) {}

/// Gives the text size plus the padding and the arrow.
Size Tooltip::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    const TextStyle style{t.metrics.caption_size, 400};
    const auto lines = wrap_text(ctx.font(), text_, style, tooltip_max_width);
    f32 w = 0;
    for (const TextLine& l : lines) {
        w = std::max(w, l.width);
    }
    const f32 h = ctx.font().shape(text_, style).height() + line_height(style) * static_cast<f32>(lines.size() - 1);
    return {std::ceil(w) + 20, std::round(h) + 14 + tooltip_arrow};
}

/// Paints the bubble, the arrow and the text. The colors are the reverse of the page, so that the tooltip stands
/// out. The arrow points to the anchor: up when the bubble is below it.
void Tooltip::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const TextStyle style{t.metrics.caption_size, 400};
    const f32 ascent = ctx.font().shape(text_, style).ascent;
    const bool below = b.y >= anchor_.bottom();
    const Rect bubble = below ? Rect{b.x, b.y + tooltip_arrow, b.width, b.height - tooltip_arrow}
                              : Rect{b.x, b.y, b.width, b.height - tooltip_arrow};
    detail::paint_shadow(painter, bubble, 6);
    painter.fill_rect(bubble, t.colors.text, 6);
    Path arrow;
    const f32 ax = std::clamp(anchor_.x + std::min(anchor_.width / 2, 14.0f), b.x + 10, b.right() - 10);
    if (below) {
        arrow.move_to({ax - tooltip_arrow, bubble.y})
            .line_to({ax, b.y})
            .line_to({ax + tooltip_arrow, bubble.y})
            .close();
    } else {
        arrow.move_to({ax - tooltip_arrow, bubble.bottom()})
            .line_to({ax, b.bottom()})
            .line_to({ax + tooltip_arrow, bubble.bottom()})
            .close();
    }
    painter.fill_path(arrow, t.colors.text);
    const auto lines = wrap_text(ctx.font(), text_, style, bubble.width - 20 + 0.5f);
    f32 baseline = bubble.y + 7 + ascent;
    for (const TextLine& l : lines) {
        const TextRun& line = ctx.font().shape(std::string_view(text_).substr(l.begin, l.end - l.begin), style);
        painter.draw_text(line, {bubble.x + 10, baseline}, t.colors.page);
        baseline += line_height(style);
    }
}

// --- MenuItem ---------------------------------------------------------------------------

/// Makes a command with a text, an action and a shortcut text.
MenuItem::MenuItem(std::string label, std::function<void()> fn, std::string keys)
    : text(std::move(label)), shortcut(std::move(keys)), action(std::move(fn)) {}

/// Makes a submenu.
MenuItem::MenuItem(std::string label, std::vector<MenuItem> children)
    : text(std::move(label)), submenu(std::move(children)) {}

/// Makes a separator line.
MenuItem MenuItem::separator() {
    MenuItem item{std::string{}};
    item.is_separator = true;
    item.enabled = false;
    return item;
}

// --- Menu -------------------------------------------------------------------------------

/// Makes a menu with items.
Menu::Menu(std::vector<MenuItem> items) : items_(std::move(items)) {}

/// Closes the open submenu, so that its close function does not use this menu after it is freed.
Menu::~Menu() {
    close_submenu();
}

/// Shows a menu as a popup.
Menu& Menu::open(Context& ctx, std::vector<MenuItem> items, PopupOptions options) {
    return ctx.root().open_popup(std::make_unique<Menu>(std::move(items)), std::move(options));
}

/// Shows a context menu with its top-left corner at a point.
Menu& Menu::open_at(Context& ctx, Point p, std::vector<MenuItem> items) {
    PopupOptions options;
    options.anchor = Rect{p.x, p.y, 0, 0};
    options.gap = 0;
    return open(ctx, std::move(items), std::move(options));
}

/// Tells if an item can have the highlight.
bool Menu::selectable(int index) const noexcept {
    if (index < 0 || static_cast<usize>(index) >= items_.size()) {
        return false;
    }
    const MenuItem& item = items_[static_cast<usize>(index)];
    return !item.is_separator && item.enabled;
}

/// Highlights an item, or no item.
void Menu::set_highlighted(int index) {
    if (!selectable(index)) {
        index = -1;
    }
    if (index == highlighted_) {
        return;
    }
    if (sub_ != nullptr && index != sub_index_) {
        close_submenu();
    }
    highlighted_ = index;
    if (root() != nullptr) {
        root()->context().invalidate();
    }
}

/// Moves the highlight to the next selectable item in a direction, with wrap.
void Menu::step(int direction) {
    const auto n = static_cast<int>(items_.size());
    if (n == 0) {
        return;
    }
    int i = highlighted_;
    for (int tries = 0; tries < n; ++tries) {
        i = i < 0 ? (direction > 0 ? 0 : n - 1) : (i + direction + n) % n;
        if (selectable(i)) {
            set_highlighted(i);
            return;
        }
    }
}

/// Gives the first menu of the chain of submenus.
Menu& Menu::base() noexcept {
    Menu* m = this;
    while (m->parent_menu_ != nullptr) {
        m = m->parent_menu_;
    }
    return *m;
}

/// Gives the text of the highlighted item.
std::string Menu::accessible_value() const {
    return highlighted_ >= 0 ? items_[static_cast<usize>(highlighted_)].text : std::string{};
}

/// Opens the submenu of the highlighted item, on the right of the menu.
void Menu::open_submenu(Context& ctx, bool focus) {
    if (highlighted_ < 0) {
        return;
    }
    const auto index = static_cast<usize>(highlighted_);
    if (items_[index].submenu.empty()) {
        return;
    }
    if (sub_ == nullptr || sub_index_ != highlighted_) {
        close_submenu();
        PopupOptions options;
        const Rect& row = rows_[index];
        // The submenu touches the menu, and its first item is level with the item that opened it.
        options.anchor = Rect{bounds().x, row.y - menu_padding, bounds().width, row.height};
        options.placement = Placement::right;
        options.gap = 2;
        options.takes_focus = focus;
        options.on_close = [this] {
            sub_ = nullptr;
            sub_index_ = -1;
        };
        sub_index_ = highlighted_;
        sub_ = &ctx.root().open_popup(std::make_unique<Menu>(items_[index].submenu), std::move(options));
        sub_->parent_menu_ = this;
    } else if (focus) {
        ctx.root().set_focus(sub_);
    }
    if (focus && sub_->highlighted_ < 0) {
        sub_->step(1);
    }
}

/// Closes the open submenu.
void Menu::close_submenu() {
    if (sub_ != nullptr && root() != nullptr) {
        root()->close_popup(sub_);
    }
    sub_ = nullptr;
    sub_index_ = -1;
}

/// Opens a submenu, or closes the chain of menus and then calls the action of the item.
void Menu::activate(Context& ctx, usize index) {
    if (index >= items_.size() || !selectable(static_cast<int>(index))) {
        return;
    }
    set_highlighted(static_cast<int>(index));
    if (!items_[index].submenu.empty()) {
        open_submenu(ctx, true);
        return;
    }
    // Copy the action: the menu closes first, so that the action can open a dialog or another menu.
    const std::function<void()> action = items_[index].action;
    ctx.root().close_popup(&base());
    if (action) {
        action();
    }
}

/// Gives the size of the longest item and the height of all items.
Size Menu::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    const TextStyle style = item_style(t);
    const bool checks = std::any_of(items_.begin(), items_.end(), [](const MenuItem& i) { return i.checked; });
    f32 text_w = 0;
    f32 shortcut_w = 0;
    bool arrows = false;
    f32 h = 2 * menu_padding;
    for (const MenuItem& item : items_) {
        if (item.is_separator) {
            h += separator_height;
            continue;
        }
        h += item_height(t);
        text_w = std::max(text_w, ctx.font().shape(item.text, style).width);
        if (!item.shortcut.empty()) {
            shortcut_w = std::max(shortcut_w, ctx.font().shape(item.shortcut, style).width);
        }
        arrows = arrows || !item.submenu.empty();
    }
    f32 w = 2 * menu_padding + 2 * item_padding_x + text_w;
    w += checks ? check_width : 0;
    w += shortcut_w > 0 ? shortcut_gap + shortcut_w : 0;
    w += arrows ? arrow_width + 8 : 0;
    return {std::ceil(std::max({w, min_menu_width, min_width_})), h};
}

/// Puts the items in rows.
void Menu::arrange_content(Context& ctx) {
    const Theme& t = ctx.theme();
    rows_.clear();
    f32 y = bounds().y + menu_padding;
    const f32 x = bounds().x + menu_padding;
    const f32 w = bounds().width - 2 * menu_padding;
    for (const MenuItem& item : items_) {
        const f32 h = item.is_separator ? separator_height : item_height(t);
        rows_.push_back(Rect{x, y, w, h});
        y += h;
    }
}

/// Paints the frame, the highlight and the items.
void Menu::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    detail::paint_shadow(painter, b, menu_radius);
    painter.fill_rect(b, popup_fill(t), menu_radius);
    painter.stroke_rect(b.inset(0.5f), Stroke{t.colors.line_strong, 1}, menu_radius);
    const TextStyle style = item_style(t);
    const bool checks = std::any_of(items_.begin(), items_.end(), [](const MenuItem& i) { return i.checked; });
    for (usize i = 0; i < items_.size(); ++i) {
        const MenuItem& item = items_[i];
        const Rect& r = rows_[i];
        if (item.is_separator) {
            const f32 y = std::round(r.y + r.height / 2) + 0.5f;
            painter.stroke_line({r.x + 4, y}, {r.right() - 4, y}, Stroke{t.colors.line, 1});
            continue;
        }
        const bool lit = static_cast<int>(i) == highlighted_;
        if (lit) {
            painter.fill_rect(r, t.colors.accent, 5);
        }
        const Color fg = !item.enabled ? t.colors.text_disabled : lit ? t.colors.on_accent : t.colors.text;
        const Color dim = !item.enabled ? t.colors.text_disabled : lit ? t.colors.on_accent : t.colors.text_muted;
        f32 x = r.x + item_padding_x;
        if (checks) {
            if (item.checked) {
                draw_icon(painter, Icon::check, Rect{x, r.y + (r.height - 12) / 2, 12, 12}, fg);
            }
            x += check_width;
        }
        const TextRun& run = ctx.font().shape(item.text, style);
        painter.draw_text(run, {x, detail::baseline_in(r, run)}, fg);
        f32 right = r.right() - item_padding_x;
        if (!item.submenu.empty()) {
            draw_icon(painter, Icon::chevron_right, Rect{right - 12, r.y + (r.height - 12) / 2, 12, 12}, dim);
            right -= arrow_width + 8;
        }
        if (!item.shortcut.empty()) {
            const TextRun& sc = ctx.font().shape(item.shortcut, style);
            painter.draw_text(sc, {right - sc.width, detail::baseline_in(r, sc)}, dim);
        }
    }
}

/// Gives the item at a point, or -1.
int Menu::item_at(Point p) const noexcept {
    for (usize i = 0; i < rows_.size(); ++i) {
        if (rows_[i].contains(p)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/// Highlights the item under the pointer, opens its submenu, and does its action when the button goes up. A right
/// release works only after the pointer moved, so the release of the press that opened a context menu does not
/// pick an item.
bool Menu::on_pointer(Context& ctx, const PointerEvent& e) {
    const int at = item_at(e.position);
    switch (e.type) {
        case PointerType::move:
            if (at >= 0) {
                armed_ = true;
                // Keep the open submenu when the pointer is on a separator or a disabled item on its way.
                if (selectable(at) || sub_ == nullptr) {
                    set_highlighted(at);
                    open_submenu(ctx, false);
                }
            }
            return true;
        case PointerType::down: return true;
        case PointerType::up:
            if (at >= 0 && (e.button == PointerButton::left || (e.button == PointerButton::right && armed_))) {
                activate(ctx, static_cast<usize>(at));
            }
            return true;
        default: return false;
    }
}

/// Moves the highlight with the arrows, goes into and out of submenus, and does the action on Enter or Space.
bool Menu::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    switch (e.key) {
        case Key::down: step(1); return true;
        case Key::up: step(-1); return true;
        case Key::home:
            highlighted_ = -1;
            step(1);
            return true;
        case Key::end:
            highlighted_ = -1;
            step(-1);
            return true;
        case Key::enter:
        case Key::space:
            if (highlighted_ >= 0) {
                activate(ctx, static_cast<usize>(highlighted_));
            }
            return true;
        case Key::right:
            if (highlighted_ >= 0 && !items_[static_cast<usize>(highlighted_)].submenu.empty()) {
                open_submenu(ctx, true);
            } else if (base().on_side_) {
                const auto fn = base().on_side_;
                fn(1);
            }
            return true;
        case Key::left:
            if (parent_menu_ != nullptr) {
                ctx.root().close_popup(this);
            } else if (on_side_) {
                const auto fn = on_side_;
                fn(-1);
            }
            return true;
        default: return false;
    }
}

// --- MenuBar ----------------------------------------------------------------------------

/// Makes a menu title with its items.
MenuTitle::MenuTitle(std::string text, std::vector<MenuItem> entries)
    : title(std::move(text)), items(std::move(entries)) {}

/// Makes a menu bar.
MenuBar::MenuBar(std::vector<MenuTitle> menus) : menus_(std::move(menus)) {}

/// Closes the open menu, so that its close function does not use the bar after it is freed.
MenuBar::~MenuBar() {
    if (menu_ != nullptr && root() != nullptr) {
        root()->close_popup(menu_);
    }
}

/// Gives the width of all titles and the bar height.
Size MenuBar::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    f32 w = 0;
    for (const MenuTitle& m : menus_) {
        w += ctx.font().shape(m.title, item_style(t)).width + 2 * item_padding_x;
    }
    return {std::ceil(w), std::round(t.metrics.body_size * 1.2f + 14)};
}

/// Puts the titles in a row, from the left.
void MenuBar::arrange_content(Context& ctx) {
    const Theme& t = ctx.theme();
    rects_.clear();
    f32 x = bounds().x;
    const f32 h = std::round(t.metrics.body_size * 1.2f + 10);
    const f32 y = bounds().y + std::round((bounds().height - h) / 2);
    for (const MenuTitle& m : menus_) {
        const f32 w = std::ceil(ctx.font().shape(m.title, item_style(t)).width + 2 * item_padding_x);
        rects_.push_back(Rect{x, y, w, h});
        x += w;
    }
}

/// Paints the titles. The open title has a lit back, and so has the hovered title.
void MenuBar::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const TextStyle style = item_style(t);
    for (usize i = 0; i < menus_.size(); ++i) {
        const Rect& r = rects_[i];
        const auto index = static_cast<int>(i);
        if (index == open_ || (open_ < 0 && focused() && index == hot_)) {
            painter.fill_rect(r, t.colors.line, 5);
        } else if (open_ < 0 && hovered() && index == hover_) {
            painter.fill_rect(r, t.colors.control, 5);
        }
        const TextRun& run = ctx.font().shape(menus_[i].title, style);
        painter.draw_text(run, {r.x + item_padding_x, detail::baseline_in(r, run)}, t.colors.text);
    }
}

/// Gives the title at a point, or -1.
int MenuBar::title_at(Point p) const noexcept {
    for (usize i = 0; i < rects_.size(); ++i) {
        if (rects_[i].contains(p)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/// Keeps the title of the menu.
bool MenuBar::set_items(usize menu, std::vector<MenuItem> items) {
    if (menu >= menus_.size()) {
        return false;
    }
    menus_[menu].items = std::move(items);
    return true;
}

/// Enables or disables an item of a menu.
bool MenuBar::set_item_enabled(usize menu, usize item, bool enabled) noexcept {
    if (menu >= menus_.size() || item >= menus_[menu].items.size()) {
        return false;
    }
    menus_[menu].items[item].enabled = enabled;
    return true;
}

/// Shows or hides the check mark of an item of a menu.
bool MenuBar::set_item_checked(usize menu, usize item, bool checked) noexcept {
    if (menu >= menus_.size() || item >= menus_[menu].items.size()) {
        return false;
    }
    menus_[menu].items[item].checked = checked;
    return true;
}

/// Opens a menu below its title. The menu that was open closes. The before-open function runs first.
void MenuBar::open_menu(Context& ctx, usize index, bool keyboard) {
    if (index >= menus_.size()) {
        return;
    }
    if (menu_ != nullptr) {
        ctx.root().close_popup(menu_);
    }
    if (before_open_) {
        const auto fn = before_open_;  // A copy: the function can change the callback.
        fn(index);
    }
    PopupOptions options;
    options.anchor = rects_[index];
    options.gap = 2;
    options.on_close = [this] {
        menu_ = nullptr;
        open_ = -1;
    };
    open_ = static_cast<int>(index);
    hot_ = open_;
    menu_ = &Menu::open(ctx, menus_[index].items, std::move(options));
    menu_->on_side_key([this, &ctx](int direction) {
        const auto n = static_cast<int>(menus_.size());
        open_menu(ctx, static_cast<usize>((hot_ + direction + n) % n), true);
    });
    if (keyboard) {
        const auto& items = menus_[index].items;
        const auto first =
            std::find_if(items.begin(), items.end(), [](const MenuItem& i) { return i.enabled && !i.is_separator; });
        if (first != items.end()) {
            menu_->set_highlighted(static_cast<int>(first - items.begin()));
        }
    }
    ctx.invalidate();
}

/// Opens a menu on a press, and changes the open menu when the pointer moves to another title.
bool MenuBar::on_pointer(Context& ctx, const PointerEvent& e) {
    const int at = title_at(e.position);
    if (e.type == PointerType::move) {
        hover_ = at;
        if (open_ >= 0 && at >= 0 && at != open_) {
            open_menu(ctx, static_cast<usize>(at));
        }
        ctx.invalidate();
        return true;
    }
    if (e.type == PointerType::down && e.button == PointerButton::left && at >= 0) {
        open_menu(ctx, static_cast<usize>(at));
        return true;
    }
    return e.type == PointerType::up;
}

/// Moves between the titles with the arrows, and opens a menu with Down, Enter or Space.
bool MenuBar::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down || menus_.empty()) {
        return false;
    }
    const auto n = static_cast<int>(menus_.size());
    switch (e.key) {
        case Key::left: hot_ = (hot_ + n - 1) % n; break;
        case Key::right: hot_ = (hot_ + 1) % n; break;
        case Key::down:
        case Key::enter:
        case Key::space: open_menu(ctx, static_cast<usize>(hot_), true); break;
        default: return false;
    }
    ctx.invalidate();
    return true;
}

// --- Dropdown ---------------------------------------------------------------------------

/// Makes a drop-down with options and a selected option.
Dropdown::Dropdown(std::vector<std::string> options, usize selected)
    : options_(std::move(options)), selected_(selected < options_.size() ? selected : 0) {}

/// Closes the open list, so that its functions do not use the drop-down after it is freed.
Dropdown::~Dropdown() {
    if (menu_ != nullptr && root() != nullptr) {
        root()->close_popup(menu_);
    }
}

/// Replaces the options.
void Dropdown::set_options(std::vector<std::string> options) {
    options_ = std::move(options);
    if (selected_ >= options_.size()) {
        selected_ = 0;
    }
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
}

/// Selects an option without a call to the change function.
void Dropdown::set_selected(usize index) noexcept {
    if (index < options_.size()) {
        selected_ = index;
        if (root() != nullptr) {
            root()->context().invalidate();
        }
    }
}

/// Selects an option and calls the change function when the option changed.
void Dropdown::choose(Context& ctx, usize index) {
    if (index >= options_.size() || index == selected_) {
        return;
    }
    selected_ = index;
    ctx.invalidate();
    if (on_change_) {
        on_change_(index);
    }
}

/// Gives the selected option.
std::string Dropdown::accessible_value() const {
    return options_.empty() ? std::string{} : options_[selected_];
}

/// Opens the list below the field, at least as wide as the field, with the selected option checked.
void Dropdown::open_list(Context& ctx) {
    if (menu_ != nullptr || options_.empty()) {
        return;
    }
    std::vector<MenuItem> items;
    items.reserve(options_.size());
    for (usize i = 0; i < options_.size(); ++i) {
        MenuItem item{options_[i], [this, &ctx, i] { choose(ctx, i); }};
        item.checked = i == selected_;
        items.push_back(std::move(item));
    }
    PopupOptions options;
    options.anchor = bounds();
    options.on_close = [this] { menu_ = nullptr; };
    menu_ = &Menu::open(ctx, std::move(items), std::move(options));
    menu_->set_min_width(bounds().width);
    menu_->set_highlighted(static_cast<int>(selected_));
    ctx.invalidate_layout();
}

/// Gives the width of the longest option plus the chevron, and the field height.
Size Dropdown::measure_content(Context& ctx, Size) {
    const Theme& t = ctx.theme();
    f32 w = 0;
    for (const std::string& o : options_) {
        w = std::max(w, ctx.font().shape(o, item_style(t)).width);
    }
    return {std::ceil(std::max(120.0f, w + 2 * 12 + 24)), t.metrics.field_height};
}

/// Paints the field, the selected option and the chevron.
void Dropdown::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const bool live = enabled();
    painter.fill_rect(b, t.colors.field, t.metrics.radius);
    const Color edge = menu_ != nullptr    ? t.colors.accent
                       : hovered() && live ? t.colors.cap_line
                                           : t.colors.line_strong;
    painter.stroke_rect(b.inset(t.metrics.border / 2), Stroke{edge, t.metrics.border}, t.metrics.radius);
    const Color fg = live ? t.colors.text : t.colors.text_disabled;
    if (!options_.empty()) {
        const TextStyle style = item_style(t);
        const TextRun& run = detail::shape_fitted(ctx.font(), options_[selected_], style, b.width - 2 * 12 - 20);
        painter.draw_text(run, {b.x + 12, detail::baseline_in(b, run)}, fg);
    }
    draw_icon(painter, Icon::chevron_down, Rect{b.right() - 12 - 14, b.y + (b.height - 14) / 2, 14, 14},
              live ? t.colors.text_muted : t.colors.text_disabled);
}

/// Opens the list on a left press. A press while the list is open closes it in Root, before it comes here.
bool Dropdown::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left) {
        open_list(ctx);
        return true;
    }
    return e.type == PointerType::up && e.button == PointerButton::left;
}

/// Opens the list with Space, Enter or Alt+Down. Up and Down select the next option directly.
bool Dropdown::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down || options_.empty()) {
        return false;
    }
    const bool alt = (e.modifiers & mod_alt) != 0;
    switch (e.key) {
        case Key::space:
        case Key::enter: open_list(ctx); return true;
        case Key::down:
            if (alt) {
                open_list(ctx);
            } else if (selected_ + 1 < options_.size()) {
                choose(ctx, selected_ + 1);
            }
            return true;
        case Key::up:
            if (selected_ > 0) {
                choose(ctx, selected_ - 1);
            }
            return true;
        case Key::home: choose(ctx, 0); return true;
        case Key::end: choose(ctx, options_.size() - 1); return true;
        default: return false;
    }
}

// --- Dialog -----------------------------------------------------------------------------

namespace {

constexpr f32 dialog_padding = 20;  ///< Space around the body and the buttons.
constexpr f32 button_gap = 8;       ///< Space between the buttons.

}  // namespace

/// Makes a dialog with a title and a width.
Dialog::Dialog(std::string title, f32 width) : title_(std::move(title)), width_(width) {}

/// Shows a dialog in the middle of the window.
Dialog& Dialog::show(Context& ctx, std::unique_ptr<Dialog> dialog) {
    PopupOptions options;
    options.placement = Placement::center;
    options.modal = true;
    return ctx.root().open_popup(std::move(dialog), std::move(options));
}

/// Puts the body widget first in the children.
void Dialog::set_body_widget(std::unique_ptr<Widget> body) {
    body_ = &add(std::move(body));
}

/// Adds a button at the left end of the button row. The button does not close the dialog.
Button& Dialog::add_left_button(std::string text, std::function<void()> action) {
    Button& b = emplace<Button>(std::move(text), ButtonKind::secondary);
    b.on_click(std::move(action));
    left_buttons_.push_back(&b);
    return b;
}

/// Adds a button at the right end of the button row.
Button& Dialog::add_button(std::string text, std::function<void()> action, DialogButton job) {
    Button& b =
        emplace<Button>(std::move(text), job == DialogButton::accept ? ButtonKind::primary : ButtonKind::secondary);
    std::function<void()> run = [this, action = std::move(action)] {
        // Copy the action: close frees the dialog after the event, but the copy must live until the call ends.
        const std::function<void()> fn = action;
        close();
        if (fn) {
            fn();
        }
    };
    b.on_click(run);
    buttons_.push_back(&b);
    if (job == DialogButton::accept) {
        accept_ = std::move(run);
        accept_button_ = &b;
    } else if (job == DialogButton::cancel) {
        cancel_ = std::move(run);
    }
    return b;
}

/// Adds a button that closes the dialog only when its check returns true.
Button& Dialog::add_checked_button(std::string text, std::function<bool()> check, DialogButton job) {
    Button& b =
        emplace<Button>(std::move(text), job == DialogButton::accept ? ButtonKind::primary : ButtonKind::secondary);
    std::function<void()> run = [this, check = std::move(check)] {
        // The check can close the dialog, so keep a copy of the function while it runs.
        const std::function<bool()> fn = check;
        if (!fn || fn()) {
            close();
        }
    };
    b.on_click(run);
    buttons_.push_back(&b);
    if (job == DialogButton::accept) {
        accept_ = std::move(run);
        accept_button_ = &b;
    } else if (job == DialogButton::cancel) {
        cancel_ = std::move(run);
    }
    return b;
}

/// Closes the dialog without a button action.
void Dialog::close() {
    if (root() != nullptr) {
        root()->close_popup(this);
    }
}

/// Gives the height of the title bar.
f32 Dialog::title_height(const Theme& t) noexcept {
    return std::round(t.metrics.heading_size * 1.2f + 26);
}

/// Gives the width and the height of the title bar, the body and the button row.
Size Dialog::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const f32 w = std::min(width_, available.width);
    f32 h = title_height(t);
    if (body_ != nullptr) {
        h += body_->measure(ctx, {w - 2 * dialog_padding, available.height}).height + 2 * dialog_padding;
    }
    if (!buttons_.empty() || !left_buttons_.empty()) {
        h += t.metrics.control_height + 2 * 14;
    }
    return {w, h};
}

/// Puts the body below the title bar, the buttons in a row on the right of the footer, and the left buttons on the
/// left of the footer.
void Dialog::arrange_content(Context& ctx) {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const bool has_footer = !buttons_.empty() || !left_buttons_.empty();
    const f32 footer = has_footer ? t.metrics.control_height + 2 * 14 : 0;
    if (body_ != nullptr) {
        const f32 top = b.y + title_height(t) + dialog_padding;
        body_->arrange(ctx, Rect{b.x + dialog_padding, top, b.width - 2 * dialog_padding,
                                 b.bottom() - footer - dialog_padding - top});
    }
    f32 x = b.right() - dialog_padding;
    const f32 y = b.bottom() - 14 - t.metrics.control_height;
    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
        const Size s = (*it)->measure(ctx, {b.width, t.metrics.control_height});
        x -= s.width;
        (*it)->arrange(ctx, Rect{x, y, s.width, s.height});
        x -= button_gap;
    }
    f32 left = b.x + dialog_padding;
    for (Button* button : left_buttons_) {
        const Size s = button->measure(ctx, {b.width, t.metrics.control_height});
        button->arrange(ctx, Rect{left, y, s.width, s.height});
        left += s.width + button_gap;
    }
}

/// Paints the shadow, the frame, the title and the dividers.
void Dialog::paint(Painter& painter, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Rect& b = bounds();
    const f32 radius = t.metrics.card_radius;
    detail::paint_shadow(painter, b, radius);
    painter.fill_rect(b, popup_fill(t), radius);
    painter.stroke_rect(b.inset(0.5f), Stroke{t.colors.line_strong, 1}, radius);
    const f32 th = title_height(t);
    const TextRun& run = ctx.font().shape(title_, TextStyle{t.metrics.heading_size, 700});
    painter.draw_text(run, {b.x + dialog_padding, detail::baseline_in(Rect{b.x, b.y, b.width, th}, run)},
                      t.colors.text);
    const f32 y1 = b.y + th - 0.5f;
    painter.stroke_line({b.x + 1, y1}, {b.right() - 1, y1}, Stroke{t.colors.line, 1});
    if (!buttons_.empty() || !left_buttons_.empty()) {
        const f32 y2 = b.bottom() - t.metrics.control_height - 2 * 14 + 0.5f;
        painter.stroke_line({b.x + 1, y2}, {b.right() - 1, y2}, Stroke{t.colors.line, 1});
    }
}

/// Clicks the accept button on Enter and the cancel button on Esc. Esc with no cancel button closes the dialog.
/// Enter does nothing while the accept button is not enabled.
bool Dialog::on_key(Context&, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    if (e.key == Key::enter && accept_) {
        if (accept_button_ != nullptr && !accept_button_->enabled()) {
            return true;
        }
        const auto run = accept_;
        run();
        return true;
    }
    if (e.key == Key::escape) {
        if (cancel_) {
            const auto run = cancel_;
            run();
        } else {
            close();
        }
        return true;
    }
    return false;
}

/// Uses every press in the dialog, so that a press does not go through to the page.
bool Dialog::on_pointer(Context&, const PointerEvent& e) {
    return e.type == PointerType::down || e.type == PointerType::up;
}

}  // namespace dc::ui

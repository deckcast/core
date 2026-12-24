// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Widgets that show above the content: tooltips, menus, the menu bar, drop-down lists and dialogs.
/// Root owns each open popup. See Root::open_popup.

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/button.hpp>
#include <deckcast/ui/root.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A short help text in a bubble. Root shows one below a widget that has a tooltip, after the pointer rests on the
/// widget for Root::tooltip_delay seconds.
class Tooltip : public Widget {
public:
    /// Makes a tooltip with a text, for a widget with bounds anchor. The arrow points to the anchor.
    Tooltip(std::string text, const Rect& anchor);

    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Gives Role::tooltip.
    [[nodiscard]] Role role() const noexcept override { return Role::tooltip; }

    /// Gives the text.
    [[nodiscard]] std::string accessible_name() const override { return text_; }

protected:
    /// Gives the text size plus the padding and the arrow.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the bubble, the arrow and the text.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string text_;
    Rect anchor_;
};

/// One entry of a menu: a command, a check item, a submenu or a separator.
struct MenuItem {
    /// Makes a command with a text, an action and a shortcut text such as "Ctrl+O".
    MenuItem(std::string text, std::function<void()> action = {}, std::string shortcut = {});
    /// Makes a submenu.
    MenuItem(std::string text, std::vector<MenuItem> submenu);
    /// Makes a separator line.
    [[nodiscard]] static MenuItem separator();

    std::string text;               ///< The label.
    std::string shortcut;           ///< The shortcut text on the right. Only a label: the app handles the key.
    std::function<void()> action;   ///< Called after the menu closes.
    std::vector<MenuItem> submenu;  ///< The items of the submenu. Empty for a command.
    bool enabled{true};             ///< A disabled item is dim and does nothing.
    bool checked{false};            ///< Shows a check mark on the left.
    bool is_separator{false};       ///< A line between groups of items.
};

/// A popup list of commands. Open one with Menu::open, or with Menu::open_at for a context menu.
/// The pointer or the arrow keys pick an item. Enter, Space or a click does the action and closes the menu.
class Menu : public Widget {
public:
    /// Makes a menu with items. Use Menu::open to show it.
    explicit Menu(std::vector<MenuItem> items);
    /// Closes the open submenu.
    ~Menu() override;
    Menu(const Menu&) = delete;
    Menu& operator=(const Menu&) = delete;

    /// Shows a menu as a popup and gives a reference to it.
    static Menu& open(Context& ctx, std::vector<MenuItem> items, PopupOptions options);

    /// Shows a context menu with its top-left corner at a point, in window coordinates.
    static Menu& open_at(Context& ctx, Point p, std::vector<MenuItem> items);

    /// Gives the items.
    [[nodiscard]] const std::vector<MenuItem>& items() const noexcept { return items_; }

    /// Gives the index of the highlighted item, or -1.
    [[nodiscard]] int highlighted() const noexcept { return highlighted_; }

    /// Highlights an item, or no item with -1. A separator or a disabled item is not highlighted.
    void set_highlighted(int index);

    /// Sets the smallest width, for example the width of a drop-down field.
    void set_min_width(f32 width) noexcept { min_width_ = width; }

    /// Gives the open submenu, or nullptr.
    [[nodiscard]] Menu* submenu() const noexcept { return sub_; }

    /// Gives the rectangle of an item, in window coordinates.
    [[nodiscard]] Rect item_rect(usize index) const noexcept { return rows_[index]; }

    /// Sets the function that the left and right arrows call when they cannot go into or out of a submenu. The
    /// menu bar uses it to go to the next menu. The value is -1 for left and 1 for right.
    void on_side_key(std::function<void(int)> fn) { on_side_ = std::move(fn); }

    /// Does the action of an item: it opens a submenu, or closes all menus and calls the action.
    void activate(Context& ctx, usize index);

    /// Gives true: the menu takes the keys.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::menu.
    [[nodiscard]] Role role() const noexcept override { return Role::menu; }
    /// Gives the text of the highlighted item.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the size of the longest item and the height of all items.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the items in rows.
    void arrange_content(Context& ctx) override;
    /// Paints the frame, the highlight and the items.
    void paint(Painter& painter, Context& ctx) const override;
    /// Highlights the item under the pointer, and does its action on release.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the highlight with the arrows and does the action on Enter or Space.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Gives the item at a point, or -1.
    [[nodiscard]] int item_at(Point p) const noexcept;
    /// Tells if an item can have the highlight.
    [[nodiscard]] bool selectable(int index) const noexcept;
    /// Moves the highlight to the next selectable item in a direction, with wrap.
    void step(int direction);
    /// Opens the submenu of the highlighted item. focus moves the keys into it.
    void open_submenu(Context& ctx, bool focus);
    /// Closes the open submenu.
    void close_submenu();
    /// Gives the first menu of the chain of submenus.
    [[nodiscard]] Menu& base() noexcept;

    std::vector<MenuItem> items_;
    std::vector<Rect> rows_;
    std::function<void(int)> on_side_;
    Menu* parent_menu_{nullptr};
    Menu* sub_{nullptr};
    int sub_index_{-1};
    int highlighted_{-1};
    f32 min_width_{0};
    bool armed_{false};
};

/// The title and the items of one menu of a MenuBar.
struct MenuTitle {
    /// Makes a menu title with its items.
    MenuTitle(std::string title, std::vector<MenuItem> items);

    std::string title;            ///< The text in the bar, such as "File".
    std::vector<MenuItem> items;  ///< The items of the menu.
};

/// A row of menu titles at the top of a window. A click on a title opens its menu. While a menu is open, the
/// pointer and the left and right arrows move to the other menus.
class MenuBar : public Widget {
public:
    /// Makes a menu bar.
    explicit MenuBar(std::vector<MenuTitle> menus);
    /// Closes the open menu.
    ~MenuBar() override;
    MenuBar(const MenuBar&) = delete;
    MenuBar& operator=(const MenuBar&) = delete;

    /// Gives the menus.
    [[nodiscard]] const std::vector<MenuTitle>& menus() const noexcept { return menus_; }

    /// Opens a menu by index. keyboard highlights its first item.
    void open_menu(Context& ctx, usize index, bool keyboard = false);

    /// Enables or disables an item of a menu, such as Edit > Undo when there is nothing to undo. Gives false when
    /// there is no such item. The change shows the next time that the menu opens.
    bool set_item_enabled(usize menu, usize item, bool enabled) noexcept;

    /// Shows or hides the check mark of an item of a menu. Gives false when there is no such item.
    bool set_item_checked(usize menu, usize item, bool checked) noexcept;

    /// Replaces all items of a menu. Gives false when there is no such menu. The change shows the next time that the
    /// menu opens.
    bool set_items(usize menu, std::vector<MenuItem> items);

    /// Sets a function that the bar calls with the index of a menu just before the menu opens, so that the app can
    /// update the items with set_items, set_item_enabled and set_item_checked.
    void on_before_open(std::function<void(usize menu)> fn) { before_open_ = std::move(fn); }

    /// Gives the index of the open menu, or -1.
    [[nodiscard]] int open_index() const noexcept { return open_; }

    /// Gives the open menu, or nullptr.
    [[nodiscard]] Menu* menu() const noexcept { return menu_; }

    /// Gives the rectangle of a title, in window coordinates.
    [[nodiscard]] Rect title_rect(usize index) const noexcept { return rects_[index]; }

    /// Gives true: Tab can reach the bar, and the arrows move between the titles.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::menu_bar.
    [[nodiscard]] Role role() const noexcept override { return Role::menu_bar; }

protected:
    /// Gives the width of all titles and the bar height.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the titles in a row.
    void arrange_content(Context& ctx) override;
    /// Paints the titles and the open or hovered title.
    void paint(Painter& painter, Context& ctx) const override;
    /// Opens a menu on a press, and changes the open menu when the pointer moves to another title.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves between the titles with the arrows, and opens a menu with Down, Enter or Space.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Gives the title at a point, or -1.
    [[nodiscard]] int title_at(Point p) const noexcept;

    std::vector<MenuTitle> menus_;
    std::vector<Rect> rects_;
    std::function<void(usize)> before_open_;
    Menu* menu_{nullptr};
    int open_{-1};
    int hot_{0};
    int hover_{-1};
};

/// A field that shows one option of a list. A click opens the list as a menu below the field.
class Dropdown : public Widget {
public:
    /// Makes a drop-down with options and the index of the selected option.
    explicit Dropdown(std::vector<std::string> options, usize selected = 0);
    /// Closes the open list.
    ~Dropdown() override;
    Dropdown(const Dropdown&) = delete;
    Dropdown& operator=(const Dropdown&) = delete;

    /// Gives the options.
    [[nodiscard]] const std::vector<std::string>& options() const noexcept { return options_; }
    /// Replaces the options. The selection moves to the first option when it is out of range.
    void set_options(std::vector<std::string> options);

    /// Gives the index of the selected option.
    [[nodiscard]] usize selected() const noexcept { return selected_; }
    /// Selects an option. The change function is not called.
    void set_selected(usize index) noexcept;

    /// Sets the function that is called when the user selects another option.
    void on_change(std::function<void(usize)> fn) { on_change_ = std::move(fn); }

    /// Opens the list.
    void open_list(Context& ctx);

    /// Tells if the list is open.
    [[nodiscard]] bool is_open() const noexcept { return menu_ != nullptr; }

    /// Gives true.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::combo_box.
    [[nodiscard]] Role role() const noexcept override { return Role::combo_box; }
    /// Gives the selected option.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the width of the longest option plus the chevron, and the field height.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the field, the selected option and the chevron.
    void paint(Painter& painter, Context& ctx) const override;
    /// Opens the list on a press.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Opens the list with Space, Enter or Alt+Down. Up and Down select the next option directly.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Selects an option and calls the change function when the option changed.
    void choose(Context& ctx, usize index);

    std::vector<std::string> options_;
    std::function<void(usize)> on_change_;
    Menu* menu_{nullptr};
    usize selected_{0};
};

/// The job of a dialog button.
enum class DialogButton {
    normal,  ///< A plain button.
    accept,  ///< The default button: Enter clicks it. It has the accent look.
    cancel,  ///< Esc clicks it.
};

/// A modal window in the window: a title bar, a body and a row of buttons on the right. The page below is dim and
/// gets no input. Each button closes the dialog, then calls its action.
class Dialog : public Widget {
public:
    /// Makes a dialog with a title and a width in logical pixels.
    explicit Dialog(std::string title, f32 width = 420);

    /// Shows a dialog in the middle of the window and gives a reference to it.
    static Dialog& show(Context& ctx, std::unique_ptr<Dialog> dialog);

    /// Sets the body widget and gives a reference to it. Call it before add_button.
    template <class T>
    T& set_body(std::unique_ptr<T> body) {
        T& ref = *body;
        set_body_widget(std::move(body));
        return ref;
    }

    /// Adds a button at the right end of the button row and gives a reference to it.
    Button& add_button(std::string text, std::function<void()> action = {}, DialogButton job = DialogButton::normal);

    /// Adds a button that calls a check first and closes the dialog only when the check returns true, for example an
    /// Open button that first opens a folder. With DialogButton::accept, Enter clicks it.
    Button& add_checked_button(std::string text, std::function<bool()> check, DialogButton job = DialogButton::normal);

    /// Adds a button at the left end of the button row and gives a reference to it, for example "Open source
    /// libraries" in the About box. The button does not close the dialog: it only calls its action.
    Button& add_left_button(std::string text, std::function<void()> action);

    /// Closes the dialog without a button action.
    void close();

    /// Gives the title.
    [[nodiscard]] const std::string& title() const noexcept { return title_; }

    /// Gives Role::dialog.
    [[nodiscard]] Role role() const noexcept override { return Role::dialog; }
    /// Gives the title.
    [[nodiscard]] std::string accessible_name() const override { return title_; }

protected:
    /// Gives the width and the height of the title bar, the body and the button row.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the body and the buttons.
    void arrange_content(Context& ctx) override;
    /// Paints the shadow, the frame, the title and the dividers.
    void paint(Painter& painter, Context& ctx) const override;
    /// Clicks the accept button on Enter and the cancel button on Esc.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Uses every press in the dialog, so that a press does not go through.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;

private:
    /// Puts the body widget first in the children.
    void set_body_widget(std::unique_ptr<Widget> body);
    /// Gives the height of the title bar.
    [[nodiscard]] static f32 title_height(const Theme& t) noexcept;

    std::string title_;
    Widget* body_{nullptr};
    std::vector<Button*> buttons_;
    std::vector<Button*> left_buttons_;
    std::function<void()> accept_;
    Button* accept_button_{nullptr};  ///< The accept button. Enter does nothing while it is not enabled.
    std::function<void()> cancel_;
    f32 width_;
};

}  // namespace dc::ui

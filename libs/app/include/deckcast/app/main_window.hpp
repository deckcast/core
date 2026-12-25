// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the main window of a program: the commands, the menu bar, the header, the pages and the status
/// bar. It works on a dc::ui::Root, so that tests and screenshots can use it without a native window.

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <deckcast/app/appearance.hpp>
#include <deckcast/app/command.hpp>
#include <deckcast/app/page.hpp>
#include <deckcast/app/pin.hpp>
#include <deckcast/base/about.hpp>
#include <deckcast/base/file_types.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

class PanelView;
class SettingsDialog;
class SettingsPage;
class ViewEditor;
struct ViewDraft;

/// The pages of the settings window, in their order.
using SettingsPages = std::vector<std::unique_ptr<SettingsPage>>;

/// Holds pages at one place. Only one page is on the screen.
class PageStack final : public ui::Stack, public PageHost {
public:
    /// Makes an empty stack with a space between the widgets of a page.
    explicit PageStack(f32 spacing = 12.0F);

    /// Adds a page and gives its column. The first page is on the screen. The number of a page is its place, from 0.
    ui::Stack& add_page();
    /// Gives the column of a page.
    [[nodiscard]] ui::Stack& page(usize index) const { return *pages_.at(index); }
    /// Gives the number of pages.
    [[nodiscard]] usize count() const noexcept override { return pages_.size(); }
    /// Shows one page and hides the others. Gives false when there is no such page.
    bool show(usize index) override;
    /// Gives the page on the screen.
    [[nodiscard]] usize current() const noexcept override { return current_; }

private:
    f32 spacing_;
    usize current_{0};
    std::vector<ui::Stack*> pages_;
};

/// The part of a window that shows where the user is, for example tabs. A program can make its own.
class Navigation {
public:
    /// Frees the navigation.
    virtual ~Navigation() = default;
    /// Runs after a page came on the screen.
    virtual void page_shown(usize page) = 0;
    /// Runs after the user changed hot keys. The default does nothing.
    virtual void hot_keys_changed() {}
    /// Runs after the names or the number of the pages changed. The default does nothing.
    virtual void pages_changed() {}

protected:
    /// Makes the base part.
    Navigation() = default;
    /// Copies the base part.
    Navigation(const Navigation&) = default;
    Navigation& operator=(const Navigation&) = default;
};

/// A row of tabs. Each tab runs a command, and is on while its page is on the screen.
class PageTabs final : public ui::Stack, public Navigation {
public:
    /// Makes one tab for each command. The first visible tab is for page 0. The label of the command is the text, and
    /// the hot key is the tooltip. The table must live longer than the tabs.
    PageTabs(const CommandTable& commands, const std::vector<std::string>& ids);

    /// Turns on the tab of the page.
    void page_shown(usize page) override;
    /// Writes the new hot keys in the tooltips.
    void hot_keys_changed() override;
    /// Writes the new labels, and hides the tabs of commands that are not visible.
    void pages_changed() override;

private:
    const CommandTable& commands_;
    std::vector<std::string> ids_;
    std::vector<ui::ToggleButton*> tabs_;
};

/// The fixed id and the title of a movable panel.
struct PanelName {
    std::string id;     ///< The name for the settings and the commands, with no dot.
    std::string title;  ///< The text in the title bar and in the Window menu.
};

/// The functions that the program gives to its window. Application::attach sets them.
struct WindowActions {
    std::function<void()> close{};                            ///< Closes the program after can_close.
    std::function<void()> quit{};                             ///< Closes the program and does not ask.
    std::function<void()> toggle_mode{};                      ///< Changes between dark and light mode.
    AboutInfo about{};                                        ///< The data of the About box.
    ui::Product product{ui::Product::deckcast};               ///< The product of the program.
    std::function<Appearance()> appearance{};                 ///< Gives the look of the program.
    std::function<void(const Appearance&)> set_appearance{};  ///< Changes the look and saves it.
    std::function<void(const HotKeys&)> save_hot_keys{};      ///< Saves the hot keys that are not the defaults.
    std::function<void(ui::WindowMode)> set_window_mode{};    ///< Changes how the window uses its display.
    std::function<ui::WindowMode()> window_mode{};            ///< Gives how the window uses its display.
    std::function<void(const LockState&)> save_lock{};        ///< Saves the PIN and the lock of the screen.
    FileTypeSet file_types{};                                 ///< The file types of the program. Can be empty.
    std::function<void(const Settings&)> save_layout{};       ///< Saves the places of the movable panels.
};

/// The base class of a main window. A derived class adds its commands, then the parts of the frame from the top to the
/// bottom, in its constructor. Call all functions on the UI thread.
class MainWindow {
public:
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;
    MainWindow(MainWindow&&) = delete;
    MainWindow& operator=(MainWindow&&) = delete;
    /// Removes the content of the root, because the widgets call the window. The root can be gone already.
    virtual ~MainWindow();

    /// Sets the functions of the program.
    void set_actions(WindowActions actions) { actions_ = std::move(actions); }

    /// Gives the commands.
    [[nodiscard]] const CommandTable& commands() const noexcept { return commands_; }
    /// Gives the menu bar. The window must have one.
    [[nodiscard]] CommandMenuBar& menu_bar() const { return *menu_bar_; }
    /// Gives a message for each fault in the commands and the menus. A test of each program checks that there is none.
    [[nodiscard]] std::vector<std::string> problems() const;

    /// Shows a page of the page stack and tells the navigation. Does nothing when there is no such page.
    void show_page(usize index);
    /// Gives the page on the screen, or 0 when the window has no page stack.
    [[nodiscard]] usize current_page() const noexcept { return pages_ == nullptr ? 0 : pages_->current(); }

    /// Uses the places of the movable panels that the user chose. Does nothing when the window has no movable panels.
    void load_layout(const Settings& saved);

    /// Uses the hot keys that the user chose, and shows them in the menus.
    void set_hot_keys(const HotKeys& chosen);
    /// Opens the settings window at the page with the name, or at the first page. It has the page Appearance, the
    /// pages of settings_pages(), the page File types when the program has them, and the page Hot keys. Without a
    /// program, it has only the pages of the window. Gives nullptr when there is no page.
    SettingsDialog* show_settings(std::string_view page = {});

    /// Opens the window to make, change and delete the views of the movable panels. Gives nullptr when the window has
    /// no movable panels or when the layout is locked.
    ViewEditor* show_view_editor();

    /// Uses the saved PIN, and locks the screen when it was locked at the last end of the program. Thus a restart does
    /// not open the lock.
    void load_lock(const LockState& saved);
    /// Sets the PIN for the lock and saves it. An empty PIN removes it. Do not call it while the screen is locked.
    void set_pin(PinHash pin);
    /// Tells if the lock has a PIN.
    [[nodiscard]] bool has_pin() const noexcept { return !lock_.pin.empty(); }
    /// Locks the screen: the window covers the display, the menu bar goes away, and only the commands of
    /// allowed_while_locked run. Without a PIN, it opens the settings window at the page for the PIN.
    void lock_screen();
    /// Tells if the screen is locked.
    [[nodiscard]] bool screen_locked() const noexcept { return lock_.locked; }
    /// Asks for the PIN, and opens the lock when it is right. Does nothing when the screen is not locked.
    void request_unlock();
    /// Asks can_close. While the screen is locked, it asks for the PIN and gives false.
    [[nodiscard]] bool close_allowed();

    /// Tells if the program can close now. To ask the user, show a dialog, give false, and call quit() from the
    /// dialog. The default gives true.
    [[nodiscard]] virtual bool can_close() { return true; }
    /// Runs after the theme changed, for a window that keeps its own copy of a color. The default does nothing.
    virtual void theme_changed() {}
    /// Runs after the user changed hot keys, for a window that shows them outside the menus and the tabs. The default
    /// does nothing.
    virtual void hot_keys_changed() {}

protected:
    /// Makes an empty frame in the root. Do not replace the content of the root while the window lives.
    MainWindow(ui::Root& root, Post post);

    /// Adds a command.
    CommandTable& add_command(Command command) { return commands_.add(std::move(command)); }
    /// Adds the commands that each program has: "app.exit" (Ctrl+Q) with the label, "app.mode" (Ctrl+Shift+D),
    /// "app.mode_system", "app.mode_dark", "app.mode_light", "app.settings" and "app.about". The name of the program is
    /// in the label of "app.about".
    void add_app_commands(std::string exit_label, const std::string& program);
    /// Gives the submenu "Theme": the mode of the system, dark and light with a check mark, and
    /// "app.mode". Put it in the View menu.
    [[nodiscard]] static CommandMenuItem mode_menu();

    /// Adds "app.full_screen" (Ctrl+Shift+F), "app.lock" and "app.unlock", and the page for the PIN in the settings
    /// window. While the screen is locked, a row with the button Unlock is at the place of the menu bar. Call it before
    /// add_menus. Put "app.full_screen" and "app.lock" in a menu.
    void add_lock_commands();
    /// Tells if a command can run while the screen is locked. The default permits none. Override it for a page for
    /// guests.
    [[nodiscard]] virtual bool allowed_while_locked(std::string_view command) const;
    /// Runs after the lock changed. Override it to show only the widgets for guests while the screen is locked: the
    /// lock stops commands, but it does not stop a widget that does its work without a command. The default does
    /// nothing.
    virtual void lock_changed(bool locked);

    /// Adds the menu bar. Add the commands first.
    CommandMenuBar& add_menus(std::vector<CommandMenu> menus);
    /// Adds the row below the menu bar and gives it.
    ui::Stack& add_header();
    /// Adds a widget below the parts that the frame has, for example a toolbar.
    template <class W, class... A>
    W& add_part(A&&... arguments) {
        return frame().template emplace<W>(std::forward<A>(arguments)...);
    }
    /// Adds the part that takes the free height, for example a row with a rail and the pages.
    template <class W, class... A>
    W& add_body(A&&... arguments) {
        W& body = add_part<W>(std::forward<A>(arguments)...);
        body.set_flex(1);
        return body;
    }
    /// Sets the function for files and folders that the user drops anywhere in the window.
    void on_drop_files(std::function<void(const std::vector<std::filesystem::path>&)> open);
    /// Uses the pages for show_page. They are a widget in the frame.
    void use_pages(PageHost& pages) { pages_ = &pages; }
    /// Uses movable panels for the pages, and saves each change of the user. Call add_panel_commands first.
    void use_panels(PanelView& panels);
    /// Adds the commands for movable panels: "layout.lock" (Ctrl+L), "layout.reset", and "panel.<id>" for each panel to
    /// show or hide it. For the views, it adds "view.1" to "view.12" (Ctrl+1 to Ctrl+9 for the first nine),
    /// "view.next" (Ctrl+Tab), "view.previous" (Ctrl+Shift+Tab) and "view.edit". Call it before add_menus.
    void add_panel_commands(const std::vector<PanelName>& panels);
    /// Gives the entries of the Window menu for the commands of add_panel_commands.
    [[nodiscard]] static std::vector<CommandMenuItem> panel_menu(const std::vector<PanelName>& panels);
    /// Gives the ids "view.1" to "view.12" of add_panel_commands, for PageTabs. Only the views that exist show.
    [[nodiscard]] static std::vector<std::string> view_commands();
    /// Gives the entries of the View menu for the commands of add_panel_commands.
    [[nodiscard]] static std::vector<CommandMenuItem> view_menu();
    /// Uses a navigation for show_page. It is a widget in the frame, or a member of the derived class.
    void use_navigation(Navigation& navigation) { navigation_ = &navigation; }
    /// Adds the status bar.
    ui::StatusBar& add_status_bar(std::string left = "Ready", std::string right = {});

    /// Makes the pages of the program for the settings window. The default gives no page.
    [[nodiscard]] virtual SettingsPages settings_pages();
    /// Runs after show_page changed the page. The default does nothing.
    virtual void page_changed(usize page);
    /// Runs on_tick again and again, with a time in seconds between two calls.
    void start_ticks(f64 seconds) { tick_seconds_ = seconds; }
    /// Runs at each tick after start_ticks. The default does nothing.
    virtual void on_tick() {}

    /// Closes the program and does not ask.
    void quit() const;
    /// Asks for a new layout and a repaint.
    void relayout() { app::relayout(root_); }
    /// Shows a dialog with a title, a message and OK.
    void show_message(const std::string& title, const std::string& message);

    ui::Root& root_;  ///< The root of the window.
    Post post_;       ///< Runs a function on the UI thread.

private:
    class Frame;

    /// Gives the outer column.
    [[nodiscard]] ui::Stack& frame() const;

    /// Shows or hides the menu bar and changes the mode of the window for the lock.
    void show_lock();
    /// Saves the PIN and the lock.
    void save_lock() const;

    /// Shows the present names of the views in the commands and the navigation.
    void update_views();
    /// Uses the views and the hot keys of the view editor, and saves them.
    void save_views(const std::vector<ViewDraft>& drafts);

    CommandTable commands_;
    WindowActions actions_;
    Frame* frame_;  ///< The outer column, or nullptr after the root deleted it.
    CommandMenuBar* menu_bar_{nullptr};
    ui::Stack* unlock_bar_{nullptr};
    LockState lock_;
    AttemptLimit attempts_;
    ui::WindowMode mode_before_lock_{ui::WindowMode::normal};
    PageHost* pages_{nullptr};
    PanelView* panels_{nullptr};
    Navigation* navigation_{nullptr};
    f64 tick_seconds_{0.0};
};

}  // namespace dc::app

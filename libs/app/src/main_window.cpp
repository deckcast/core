// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/main_window.hpp>

#include <deckcast/app/file_types_page.hpp>
#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/screen_lock.hpp>
#include <deckcast/app/settings_window.hpp>
#include <deckcast/app/view_editor.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/ui/about.hpp>

#include <algorithm>
#include <chrono>
#include <memory>
#include <unordered_set>
#include <utility>

namespace dc::app {

/// The outer column. It runs the ticks of the window.
class MainWindow::Frame final : public ui::Stack {
public:
    /// Makes the column for a window.
    explicit Frame(MainWindow& window) : ui::Stack(ui::Axis::vertical, 0.0F), window_(window) {
        set_align(ui::Align::stretch);
    }
    /// Tells the window that its widgets are gone.
    ~Frame() override {
        window_.frame_ = nullptr;
        window_.menu_bar_ = nullptr;
        window_.unlock_bar_ = nullptr;
        window_.pages_ = nullptr;
        window_.panels_ = nullptr;
        window_.navigation_ = nullptr;
    }

protected:
    /// Runs the window, then asks for the next tick.
    bool on_tick(ui::Context& ctx) override {
        const bool changed = ui::Stack::on_tick(ctx);
        if (window_.tick_seconds_ <= 0.0) {
            return changed;
        }
        window_.on_tick();
        ctx.request_tick_at(ctx.now() + window_.tick_seconds_);
        return true;
    }

private:
    MainWindow& window_;
};

/// Keeps the space for the columns of the pages.
PageStack::PageStack(f32 spacing) : ui::Stack(ui::Axis::vertical, 0.0F), spacing_(spacing) {
    set_align(ui::Align::stretch);
}

/// Hides each page but the first.
ui::Stack& PageStack::add_page() {
    auto& page = emplace<ui::Stack>(ui::Axis::vertical, spacing_);
    page.set_align(ui::Align::stretch);
    page.set_flex(1);
    page.set_visible(pages_.empty());
    pages_.push_back(&page);
    return page;
}

/// Changes only the visible flags. The caller asks for the layout.
bool PageStack::show(usize index) {
    if (index >= pages_.size()) {
        return false;
    }
    for (usize i = 0; i < pages_.size(); ++i) {
        pages_[i]->set_visible(i == index);
    }
    current_ = index;
    return true;
}

/// Makes a button for each command.
PageTabs::PageTabs(const CommandTable& commands, const std::vector<std::string>& ids)
    : ui::Stack(ui::Axis::horizontal, 8.0F), commands_(commands), ids_(ids) {
    set_align(ui::Align::center);
    for (const std::string& id : ids_) {
        const Command* c = commands.find(id);
        auto& tab = emplace<ui::ToggleButton>(c == nullptr ? id : c->label);
        tab.on_change([&commands, id](bool) { (void)commands.run(id); });
        tabs_.push_back(&tab);
    }
    PageTabs::hot_keys_changed();
}

/// A tab with no hot key has no tooltip.
void PageTabs::hot_keys_changed() {
    for (usize i = 0; i < tabs_.size(); ++i) {
        tabs_[i]->set_tooltip(to_string(commands_.hot_key(ids_[i])));
    }
}

/// Turns the other tabs off. A hidden tab has no page.
void PageTabs::page_shown(usize page) {
    usize visible = 0;
    for (ui::ToggleButton* tab : tabs_) {
        tab->set_on(tab->visible() && visible == page);
        visible += tab->visible() ? usize{1} : usize{0};
    }
}

/// Reads the table again.
void PageTabs::pages_changed() {
    for (usize i = 0; i < tabs_.size(); ++i) {
        tabs_[i]->set_visible(commands_.visible(ids_[i]));
        if (const Command* c = commands_.find(ids_[i]); c != nullptr) {
            tabs_[i]->set_text(c->label);
        }
    }
}

/// Puts the frame in the root.
MainWindow::MainWindow(ui::Root& root, Post post)
    : root_(root), post_(std::move(post)), frame_(&root.set_content(std::make_unique<Frame>(*this))) {}

/// The native window can close first and take the root with it. Then there is nothing to remove.
MainWindow::~MainWindow() {
    if (frame_ != nullptr) {
        root_.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical));
    }
}

/// Gives the frame as its base class, because the header does not have the class.
ui::Stack& MainWindow::frame() const {
    return *frame_;
}

/// Adds the messages of the table and the commands that are missing in a menu or used in no menu.
std::vector<std::string> MainWindow::problems() const {
    std::vector<std::string> out = commands_.problems();
    if (menu_bar_ == nullptr) {
        return out;
    }
    std::unordered_set<std::string> used;
    for (const std::string& id : menu_bar_->command_ids()) {
        used.insert(id);
        if (commands_.find(id) == nullptr) {
            out.push_back("A menu uses the command " + id + ", which is not in the table.");
        }
    }
    for (const Command& c : commands_.commands()) {
        if (!c.hot_key.empty() && !used.contains(c.id)) {
            out.push_back("The command " + c.id + " has the hot key " + c.hot_key + ", but no menu shows it.");
        }
    }
    return out;
}

/// Shows the page, then tells the navigation and the derived class.
void MainWindow::show_page(usize index) {
    if (pages_ == nullptr || !pages_->show(index)) {
        return;
    }
    if (navigation_ != nullptr) {
        navigation_->page_shown(index);
    }
    page_changed(index);
    relayout();
}

/// Tells the navigation and the derived class. The menus read the table each time that they open.
void MainWindow::set_hot_keys(const HotKeys& chosen) {
    commands_.set_hot_keys(chosen);
    if (navigation_ != nullptr) {
        navigation_->hot_keys_changed();
    }
    hot_keys_changed();
}

/// Adds the pages of the frame around the pages of the program.
SettingsDialog* MainWindow::show_settings(std::string_view page) {
    SettingsPages pages;
    if (actions_.appearance && actions_.set_appearance) {
        pages.push_back(
            std::make_unique<AppearancePage>(actions_.appearance(), actions_.product, actions_.set_appearance));
    }
    for (auto& own : settings_pages()) {
        pages.push_back(std::move(own));
    }
    if (!actions_.file_types.types.empty()) {
        const auto program = current_program();
        pages.push_back(std::make_unique<FileTypesPage>(
            actions_.file_types, file_types_installed(actions_.file_types, program), [this, program](bool on) {
                const auto done =
                    on ? install_file_types(actions_.file_types, program) : remove_file_types(actions_.file_types);
                if (!done.ok()) {
                    show_message("The file types did not change", done.error().message);
                }
            }));
    }
    if (unlock_bar_ != nullptr) {
        pages.push_back(std::make_unique<ScreenLockPage>(has_pin(), [this](PinHash pin) { set_pin(std::move(pin)); }));
    }
    if (menu_bar_ != nullptr && actions_.save_hot_keys) {
        pages.push_back(std::make_unique<HotKeysPage>(commands_, menu_bar_->layout(), [this](const HotKeys& keys) {
            set_hot_keys(keys);
            actions_.save_hot_keys(commands_.changed_hot_keys());
        }));
    }
    return pages.empty() ? nullptr : &SettingsDialog::show(root_, std::move(pages), page);
}

/// Has no pages.
SettingsPages MainWindow::settings_pages() {
    return {};
}

/// Does nothing.
void MainWindow::page_changed(usize /*page*/) {}

/// Adds the commands. An action that the program did not set does nothing.
void MainWindow::add_app_commands(std::string exit_label, const std::string& program) {
    const auto call = [](const std::function<void()>& action) {
        if (action) {
            action();
        }
    };
    /// Makes a command that chooses a mode, with a check mark on the present choice.
    const auto mode_command = [this](std::string id, std::string label, ModeChoice mode) {
        return Command{.id = std::move(id),
                       .label = std::move(label),
                       .action =
                           [this, mode] {
                               if (actions_.appearance && actions_.set_appearance) {
                                   Appearance look = actions_.appearance();
                                   look.mode = mode;
                                   actions_.set_appearance(look);
                               }
                           },
                       .checked = [this, mode] { return actions_.appearance && actions_.appearance().mode == mode; }};
    };
    commands_.add(mode_command("app.mode_system", "Same as the system", ModeChoice::system))
        .add(mode_command("app.mode_dark", "Dark", ModeChoice::dark))
        .add(mode_command("app.mode_light", "Light", ModeChoice::light));
    commands_
        .add({.id = "app.exit",
              .label = std::move(exit_label),
              .hot_key = "Ctrl+Q",
              .action = [this, call] { call(actions_.close); }})
        .add({.id = "app.mode",
              .label = "Swap dark and light",
              .hot_key = "Ctrl+Shift+D",
              .action = [this, call] { call(actions_.toggle_mode); }})
        .add({.id = "app.settings", .label = "Settings...", .action = [this] { (void)show_settings(); }})
        .add({.id = "app.about", .label = "About " + program, .action = [this, program] {
                  AboutInfo about = actions_.about;
                  if (about.product.empty()) {
                      about.product = program;
                  }
                  ui::show_about(root_.context(), std::move(about));
              }});
}

/// The hot key of "app.mode" must be in a menu, so that the user can find it.
CommandMenuItem MainWindow::mode_menu() {
    return {"Theme", {"app.mode_system", "app.mode_dark", "app.mode_light", "-", "app.mode"}};
}

/// Connects the panels to the settings of the program.
void MainWindow::use_panels(PanelView& panels) {
    panels_ = &panels;
    use_pages(panels);
    panels.on_change([this] {
        if (actions_.save_layout) {
            Settings settings;
            panels_->save(settings);
            actions_.save_layout(settings);
        }
    });
    update_views();
}

/// The number of views can change, so the window shows its page again.
void MainWindow::load_layout(const Settings& saved) {
    if (panels_ != nullptr) {
        panels_->load(saved);
        update_views();
        show_page(panels_->current());
    }
}

/// A command with no view keeps its last label, because no menu shows it.
void MainWindow::update_views() {
    const auto ids = view_commands();
    for (usize i = 0; i < panels_->count(); ++i) {
        commands_.set_label(ids[i], panels_->views()[i].name);
    }
    if (navigation_ != nullptr) {
        navigation_->pages_changed();
        navigation_->page_shown(panels_->current());
    }
}

/// Copies the views and their hot keys for the editor.
ViewEditor* MainWindow::show_view_editor() {
    if (panels_ == nullptr || panels_->locked()) {
        return nullptr;
    }
    const auto ids = view_commands();
    ViewEditorData data;
    for (usize i = 0; i < panels_->count(); ++i) {
        data.views.push_back({panels_->views()[i], commands_.hot_key(ids[i])});
    }
    data.selected = panels_->current();
    for (const std::string& id : panels_->panel_ids()) {
        data.panels.push_back({id, panels_->panel(id)->accessible_name()});
    }
    data.original = [this](std::string_view id) { return panels_ == nullptr ? nullptr : panels_->original(id); };
    data.key_user = [this, ids](HotKey key) -> std::string {
        for (const Command& c : commands_.commands()) {
            if (commands_.hot_key(c.id) == key && std::ranges::find(ids, c.id) == ids.end()) {
                return c.label;
            }
        }
        return {};
    };
    data.save = [this](const std::vector<ViewDraft>& drafts) { save_views(drafts); };
    return &ViewEditor::show(root_, std::move(data));
}

/// The hot key of a view moves with the view, because the commands have the numbers of the places.
void MainWindow::save_views(const std::vector<ViewDraft>& drafts) {
    if (panels_ == nullptr) {
        return;
    }
    HotKeys keys = commands_.changed_hot_keys();
    std::vector<NamedView> views;
    const auto ids = view_commands();
    for (usize i = 0; i < ids.size(); ++i) {
        keys.erase(ids[i]);
        if (i < drafts.size()) {
            keys[ids[i]] = drafts[i].hot_key;
            views.push_back(drafts[i].view);
        }
    }
    panels_->set_views(std::move(views));
    update_views();
    set_hot_keys(keys);
    if (actions_.save_hot_keys) {
        actions_.save_hot_keys(commands_.changed_hot_keys());
    }
    show_page(panels_->current());
}

/// The commands look at the panels only when they run, because the program makes the panels later.
void MainWindow::add_panel_commands(const std::vector<PanelName>& panels) {
    const auto unlocked = [this] { return panels_ != nullptr && !panels_->locked(); };
    add_command({.id = "layout.lock",
                 .label = "Lock layout",
                 .hot_key = "Ctrl+L",
                 .action = [this] { panels_->set_locked(!panels_->locked()); },
                 .enabled = [this] { return panels_ != nullptr; },
                 .checked = [this] { return panels_ != nullptr && panels_->locked(); }});
    add_command({.id = "layout.reset",
                 .label = "Reset layout",
                 .action = [this] { panels_->reset(); },
                 .enabled = [this, unlocked] { return unlocked() && panels_->can_reset(); }});
    for (const PanelName& p : panels) {
        const auto shown = [this, id = p.id] { return panels_->count() > 0 && panels_->layout().shows(id); };
        add_command({.id = "panel." + p.id,
                     .label = p.title,
                     .action = [this, id = p.id, shown] { panels_->set_panel_shown(id, !shown()); },
                     .enabled = unlocked,
                     .checked = [this, shown] { return panels_ != nullptr && shown(); }});
    }

    const auto ids = view_commands();
    for (usize i = 0; i < ids.size(); ++i) {
        const auto exists = [this, i] { return panels_ != nullptr && i < panels_->count(); };
        add_command({.id = ids[i],
                     .label = "View " + std::to_string(i + 1),
                     .hot_key = i < 9 ? "Ctrl+" + std::to_string(i + 1) : std::string(),
                     .action = [this, i] { show_page(i); },
                     .enabled = exists,
                     .checked = [this, i, exists] { return exists() && panels_->current() == i; },
                     .visible = exists});
    }
    // The step is count - 1 for the previous view, so that the number does not go below 0.
    const auto step = [this](bool forward) {
        show_page((panels_->current() + (forward ? 1 : panels_->count() - 1)) % panels_->count());
    };
    const auto many = [this] { return panels_ != nullptr && panels_->count() > 1; };
    add_command({.id = "view.next",
                 .label = "Next view",
                 .hot_key = "Ctrl+Tab",
                 .action = [step] { step(true); },
                 .enabled = many});
    add_command({.id = "view.previous",
                 .label = "Previous view",
                 .hot_key = "Ctrl+Shift+Tab",
                 .action = [step] { step(false); },
                 .enabled = many});
    add_command({.id = "view.edit",
                 .label = "Edit views...",
                 .action = [this] { (void)show_view_editor(); },
                 .enabled = unlocked});
}

/// Counts from 1, as the hot keys do.
std::vector<std::string> MainWindow::view_commands() {
    std::vector<std::string> ids;
    for (usize i = 1; i <= kMaxViews; ++i) {
        ids.push_back("view." + std::to_string(i));
    }
    return ids;
}

/// Puts the views first.
std::vector<CommandMenuItem> MainWindow::view_menu() {
    std::vector<CommandMenuItem> items;
    for (std::string& id : view_commands()) {
        items.emplace_back(std::move(id));
    }
    for (const char* id : {"-", "view.next", "view.previous", "-", "view.edit"}) {
        items.emplace_back(id);
    }
    return items;
}

/// Puts the panels first, then the layout.
std::vector<CommandMenuItem> MainWindow::panel_menu(const std::vector<PanelName>& panels) {
    std::vector<CommandMenuItem> items;
    for (const PanelName& p : panels) {
        items.emplace_back("panel." + p.id);
    }
    items.emplace_back("-");
    items.emplace_back("layout.lock");
    items.emplace_back("layout.reset");
    return items;
}

/// The row for the button is hidden until the lock closes.
void MainWindow::add_lock_commands() {
    add_command(
        {.id = "app.full_screen",
         .label = "Full screen",
         .hot_key = "Ctrl+Shift+F",
         .action =
             [this] {
                 const bool on = actions_.window_mode() == ui::WindowMode::normal;
                 actions_.set_window_mode(on ? ui::WindowMode::full_screen : ui::WindowMode::normal);
             },
         .enabled = [this] { return actions_.window_mode && actions_.set_window_mode; },
         .checked = [this] { return actions_.window_mode && actions_.window_mode() != ui::WindowMode::normal; }});
    add_command({.id = "app.lock", .label = "Lock the screen...", .action = [this] { lock_screen(); }});
    add_command({.id = "app.unlock", .label = "Unlock the screen...", .action = [this] { request_unlock(); }});
    unlock_bar_ = &frame().emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    unlock_bar_->set_padding(ui::Insets{8, 4, 8, 4});
    unlock_bar_->emplace<ui::Spacer>();
    unlock_bar_->emplace<ui::Button>("Unlock").on_click([this] { request_unlock(); });
    unlock_bar_->set_visible(false);
}

/// Permits no command.
bool MainWindow::allowed_while_locked(std::string_view /*command*/) const {
    return false;
}

/// Does nothing.
void MainWindow::lock_changed(bool /*locked*/) {}

/// A lock with no PIN stays open, because the user could not open it again.
void MainWindow::load_lock(const LockState& saved) {
    lock_ = saved;
    lock_.locked = saved.locked && has_pin() && unlock_bar_ != nullptr;
    if (lock_.locked) {
        show_lock();
    }
}

/// Saves at once, so that the lock works after a restart.
void MainWindow::set_pin(PinHash pin) {
    lock_.pin = std::move(pin);
    save_lock();
}

/// Gives the present state to the program.
void MainWindow::save_lock() const {
    if (actions_.save_lock) {
        actions_.save_lock(lock_);
    }
}

/// Closes the menus and dialogs, because a guest could use them.
void MainWindow::lock_screen() {
    if (lock_.locked || unlock_bar_ == nullptr) {
        return;
    }
    if (!has_pin()) {
        (void)show_settings(ScreenLockPage::title);
        return;
    }
    root_.close_popups();
    lock_.locked = true;
    save_lock();
    show_lock();
}

/// The window goes back to the mode that it had before the lock.
void MainWindow::show_lock() {
    const bool locked = lock_.locked;
    commands_.set_filter(locked
                             ? [this](const std::string& id) { return id == "app.unlock" || allowed_while_locked(id); }
                             : std::function<bool(const std::string&)>{});
    unlock_bar_->set_visible(locked);
    if (menu_bar_ != nullptr) {
        menu_bar_->set_visible(!locked);
    }
    if (actions_.set_window_mode && actions_.window_mode) {
        if (locked) {
            mode_before_lock_ = actions_.window_mode();
        }
        actions_.set_window_mode(locked ? ui::WindowMode::locked : mode_before_lock_);
    }
    lock_changed(locked);
    relayout();
}

/// The limit of the attempts is in the window and not in the dialog. Thus a new dialog does not give new attempts.
void MainWindow::request_unlock() {
    if (!lock_.locked || root_.popup_count() > 0) {
        return;
    }
    show_pin_dialog(root_, [this](const std::string& typed) {
        const std::string problem = attempts_.check(lock_.pin, typed, std::chrono::steady_clock::now());
        if (problem.empty()) {
            lock_.locked = false;
            save_lock();
            show_lock();
        }
        return problem;
    });
}

/// A guest must not end the program.
bool MainWindow::close_allowed() {
    if (lock_.locked) {
        request_unlock();
        return false;
    }
    return can_close();
}

/// Adds the bar to the frame.
CommandMenuBar& MainWindow::add_menus(std::vector<CommandMenu> menus) {
    menu_bar_ = &frame().emplace<CommandMenuBar>(commands_, std::move(menus));
    return *menu_bar_;
}

/// Uses the space of the programs.
ui::Stack& MainWindow::add_header() {
    auto& header = frame().emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    header.set_padding(ui::Insets{16, 10, 16, 6}).set_align(ui::Align::center);
    return header;
}

/// A widget inside the window can take the files first, for example a cover box.
void MainWindow::on_drop_files(std::function<void(const std::vector<std::filesystem::path>&)> open) {
    frame().on_drop_files([open = std::move(open)](ui::Context& /*ctx*/,
                                                   const std::vector<std::filesystem::path>& files) { open(files); });
}

/// Adds the bar to the frame.
ui::StatusBar& MainWindow::add_status_bar(std::string left, std::string right) {
    return frame().emplace<ui::StatusBar>(std::move(left), std::move(right));
}

/// Calls the function of the program.
void MainWindow::quit() const {
    if (actions_.quit) {
        actions_.quit();
    }
}

/// Makes a dialog with a text that can have more than one line.
void MainWindow::show_message(const std::string& title, const std::string& message) {
    auto dialog = std::make_unique<ui::Dialog>(title, 460.0F);
    dialog->set_body(std::make_unique<ui::Label>(message)).set_wrap(true);
    dialog->add_button("OK", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

}  // namespace dc::app

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/main_window.hpp>

#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/settings_window.hpp>
#include <deckcast/ui/about.hpp>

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

/// Turns the other tabs off.
void PageTabs::page_shown(usize page) {
    for (usize i = 0; i < tabs_.size(); ++i) {
        tabs_[i]->set_on(i == page);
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

/// Adds the four commands. An action that the program did not set does nothing.
void MainWindow::add_app_commands(std::string exit_label, const std::string& program) {
    const auto call = [](const std::function<void()>& action) {
        if (action) {
            action();
        }
    };
    commands_
        .add({.id = "app.exit",
              .label = std::move(exit_label),
              .hot_key = "Ctrl+Q",
              .action = [this, call] { call(actions_.close); }})
        .add({.id = "app.mode",
              .label = "Dark or light mode",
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
}

/// The panels read the settings.
void MainWindow::load_layout(const Settings& saved) {
    if (panels_ != nullptr) {
        panels_->load(saved);
    }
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
    add_command(
        {.id = "layout.reset", .label = "Reset layout", .action = [this] { panels_->reset(); }, .enabled = unlocked});
    for (const PanelName& p : panels) {
        const auto shown = [this, id = p.id] { return panels_->count() > 0 && panels_->layout().shows(id); };
        add_command({.id = "panel." + p.id,
                     .label = p.title,
                     .action = [this, id = p.id, shown] { panels_->set_panel_shown(id, !shown()); },
                     .enabled = [this, id = p.id, unlocked] { return unlocked() && panels_->has_panel(id); },
                     .checked = [this, shown] { return panels_ != nullptr && shown(); }});
    }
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

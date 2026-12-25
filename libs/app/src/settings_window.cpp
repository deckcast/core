// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/settings_window.hpp>

#include <deckcast/app/page.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <unordered_map>
#include <utility>

namespace dc::app {

namespace {

/// The space that the title, the buttons and the edges of the window need, in logical pixels.
constexpr f32 kDialogEdges = 170.0F;
/// The smallest height of the pages, in logical pixels.
constexpr f32 kMinPageHeight = 160.0F;

/// The products in the order of the accent list.
constexpr std::array kAccents{ui::Product::deckcast, ui::Product::air, ui::Product::floor, ui::Product::dub,
                              ui::Product::label,    ui::Product::vox, ui::Product::roll};

/// The sizes in the size list, in percent.
constexpr std::array<u32, 6> kSizes{80, 90, 100, 110, 125, 150};

/// The modes in the order of the mode list, and their texts.
constexpr std::array kModes{ModeChoice::system, ModeChoice::dark, ModeChoice::light};
constexpr std::array kModeTexts{"Same as the system", "Dark", "Light"};

/// Gives the place of a value in a list, or 0.
template <class List, class T>
usize index_of(const List& list, const T& value) {
    const auto it = std::ranges::find(list, value);
    return it == list.end() ? 0 : static_cast<usize>(it - list.begin());
}

}  // namespace

/// Puts the list on the left, and a scroll view with a form on each page.
SettingsDialog::SettingsDialog(SettingsPages pages, f32 height)
    : SaveDialog("Settings", 720.0F, "Save"), pages_(std::move(pages)) {
    auto& row = content().emplace<ui::Stack>(ui::Axis::horizontal, 16.0F);
    row.set_align(ui::Align::stretch).set_fixed_size({0, height});
    auto& list = row.emplace<ui::Stack>(ui::Axis::vertical, 6.0F);
    list.set_align(ui::Align::stretch).set_fixed_size({150, 0});
    stack_ = &row.emplace<PageStack>();
    stack_->set_flex(1);
    for (const auto& page : pages_) {
        auto& tab = list.emplace<ui::ToggleButton>(page->name());
        tab.on_change([this, index = tabs_.size()](bool) { show_page(index); });
        tabs_.push_back(&tab);
        auto& view = stack_->add_page().emplace<ui::ScrollView>();
        view.set_flex(1);
        auto& form = view.set_content(std::make_unique<Form>(170.0F));
        form.set_padding(ui::Insets{0, 0, 14, 4});  // The scroll bar is in the space on the right.
        page->build(form);
    }
    show_page(0);
}

/// Keeps the window inside a small root.
SettingsDialog& SettingsDialog::show(ui::Root& root, SettingsPages pages, std::string_view page) {
    usize first = 0;
    for (usize i = 0; i < pages.size(); ++i) {
        if (pages[i]->name() == page) {
            first = i;
        }
    }
    const f32 height = std::clamp(root.size().height - kDialogEdges, kMinPageHeight, 400.0F);
    auto dialog = std::make_unique<SettingsDialog>(std::move(pages), height);
    dialog->show_page(first);
    auto& shown = *dialog;
    ui::Dialog::show(root.context(), std::move(dialog));
    return shown;
}

/// Turns on the button of the page only.
void SettingsDialog::show_page(usize index) {
    if (!stack_->show(index)) {
        return;
    }
    for (usize i = 0; i < tabs_.size(); ++i) {
        tabs_[i]->set_on(i == index);
    }
    if (root() != nullptr) {
        relayout(*root());
    }
}

/// Saves nothing when one page has a problem.
std::string SettingsDialog::save() {
    for (usize i = 0; i < pages_.size(); ++i) {
        if (auto problem = pages_[i]->check(); !problem.empty()) {
            show_page(i);
            return problem;
        }
    }
    for (const auto& page : pages_) {
        page->save();
    }
    return {};
}

/// Adds a size that is not in the list, for example from a settings file that the user changed.
AppearancePage::AppearancePage(Appearance look, ui::Product own, std::function<void(const Appearance&)> save_look)
    : SettingsPage("Appearance"),
      look_(look),
      own_(own),
      save_look_(std::move(save_look)),
      sizes_(kSizes.begin(), kSizes.end()) {
    if (std::ranges::find(sizes_, look_.size_percent) == sizes_.end()) {
        sizes_.insert(std::ranges::upper_bound(sizes_, look_.size_percent), look_.size_percent);
    }
}

/// Marks the color of the program itself in the list.
void AppearancePage::build(Form& form) {
    std::vector<std::string> accents;
    for (const auto product : kAccents) {
        accents.push_back(std::string(ui::to_string(product)) + (product == own_ ? " (this program)" : ""));
    }
    std::vector<std::string> sizes;
    for (const u32 percent : sizes_) {
        sizes.push_back(std::to_string(percent) + " %");
    }
    mode_ = &form.add_choice("Theme", {kModeTexts.begin(), kModeTexts.end()}, index_of(kModes, look_.mode));
    accent_ = &form.add_choice("Color", std::move(accents), index_of(kAccents, look_.accent));
    size_ = &form.add_choice("Size of text and controls", std::move(sizes), index_of(sizes_, look_.size_percent));
}

/// Reads the lists.
void AppearancePage::save() {
    look_.mode = kModes.at(mode_->selected());
    look_.accent = kAccents.at(accent_->selected());
    look_.size_percent = sizes_.at(size_->selected());
    save_look_(look_);
}

/// Starts the input, or stops it on a second click.
void HotKeyField::activate(ui::Context& ctx) {
    waiting_ = !waiting();
    ctx.invalidate();
}

/// Uses each key while the field waits, so that a key does not do something in the window.
bool HotKeyField::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (!waiting()) {
        return ui::Pressable::on_key(ctx, event);
    }
    if (event.type != ui::KeyType::down) {
        return true;
    }
    const HotKey pressed = hot_key_of(event);
    const bool plain = pressed.modifiers == ui::mod_none;
    if (event.key == ui::Key::tab && (event.modifiers & ~ui::mod_shift) == 0) {
        waiting_ = false;
        return false;  // The root moves the focus.
    }
    if (to_string(pressed).empty() || to_string(HotKey{pressed.key, pressed.character, ui::mod_none}).empty()) {
        return true;  // A modifier alone, or a key that cannot be a hot key.
    }
    waiting_ = false;
    const HotKey before = hot_key_;
    if (plain && event.key == ui::Key::backspace) {
        hot_key_ = {};
    } else if (!plain || event.key != ui::Key::escape) {
        hot_key_ = pressed;
    }
    if (on_change_ && !(hot_key_ == before)) {
        on_change_();
    }
    ctx.invalidate();
    return true;
}

/// Uses the size of the other fields.
ui::Size HotKeyField::measure_content(ui::Context& ctx, ui::Size available) {
    return {std::min(180.0F, available.width), ctx.theme().metrics.field_height};
}

/// Paints the look of a text field, with the accent as its border while it waits.
void HotKeyField::paint(ui::Painter& painter, ui::Context& ctx) const {
    const ui::Theme& t = ctx.theme();
    const ui::Rect& b = bounds();
    painter.fill_rect(b, t.colors.field, t.metrics.radius);
    painter.stroke_rect(b.inset(t.metrics.border / 2),
                        ui::Stroke{waiting() ? t.colors.accent : t.colors.line_strong, t.metrics.border},
                        t.metrics.radius);
    const ui::TextRun& run = ctx.font().shape(text(), ui::TextStyle{t.metrics.body_size});
    const f32 baseline = b.y + (b.height - run.height()) / 2 + run.ascent;
    painter.draw_text(run, {b.x + 12, baseline}, hot_key_.empty() || waiting() ? t.colors.text_muted : t.colors.text);
}

/// Shows what the user can do while the field waits.
std::string HotKeyField::text() const {
    if (waiting()) {
        return "Press a key. Backspace: none.";
    }
    return hot_key_.empty() ? "None" : to_string(hot_key_);
}

/// Keeps the parts of the program.
HotKeysPage::HotKeysPage(const CommandTable& commands, const std::vector<CommandMenu>& menus,
                         std::function<void(const HotKeys&)> save_keys)
    : SettingsPage("Hot keys"), commands_(commands), menus_(menus), save_keys_(std::move(save_keys)) {}

/// Makes a group for each menu.
void HotKeysPage::build(Form& form) {
    form.add_note("Click a hot key, then press the new key.");
    for (const CommandMenu& menu : menus_) {
        form.add_heading(menu.title);
        add_items(form, menu.items, "");
    }
    form.emplace<ui::Button>("Use the default hot keys").on_click([this, &form] {
        reset();
        if (form.root() != nullptr) {
            form.root()->context().invalidate();
        }
    });
}

/// A command can be in two menus. It gets one field.
void HotKeysPage::add_items(Form& form, const std::vector<CommandMenuItem>& items, const std::string& path) {
    for (const CommandMenuItem& item : items) {
        if (!item.submenu.empty()) {
            add_items(form, item.submenu, path + item.id + ": ");
            continue;
        }
        const Command* command = commands_.find(item.id);
        if (command == nullptr || !commands_.visible(item.id) ||
            std::ranges::find(rows_, item.id, &Row::id) != rows_.end()) {
            continue;
        }
        std::string label = path + command->label;
        auto& field = form.add_field<HotKeyField>(label, commands_.hot_key(item.id));
        rows_.push_back({item.id, std::move(label), &field});
    }
}

/// Names both commands, so that the user can find them.
std::string HotKeysPage::check() const {
    std::unordered_map<u32, const Row*> used;
    for (const Row& row : rows_) {
        const HotKey key = row.field->hot_key();
        if (key.empty()) {
            continue;
        }
        if (const auto [it, added] = used.emplace(key.code(), &row); !added) {
            return "\"" + it->second->label + "\" and \"" + row.label + "\" have the same hot key " + to_string(key) +
                   ".";
        }
    }
    return {};
}

/// Collects the fields.
void HotKeysPage::save() {
    HotKeys keys;
    for (const Row& row : rows_) {
        keys[row.id] = row.field->hot_key();
    }
    save_keys_(keys);
}

/// Reads the defaults from the table.
void HotKeysPage::reset() {
    for (const Row& row : rows_) {
        row.field->set_hot_key(commands_.default_hot_key(row.id));
    }
}

}  // namespace dc::app

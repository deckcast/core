// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/station_fields.hpp>

#include <deckcast/base/text.hpp>
#include <deckcast/broadcast_ui/station_text.hpp>

#include <algorithm>

namespace dc::broadcast_ui {

using broadcast::ItemKind;
using broadcast::MediaItem;
using broadcast::StartMode;

/// Each button gives its step to the function.
DateSteps::DateSteps(const std::string& noun) : ui::Stack(ui::Axis::horizontal, 8.0F) {
    set_align(ui::Align::center);
    const auto step = [this](ui::Pressable& button, int by) {
        button.on_click([this, by] {
            if (on_step_) {
                on_step_(by);
            }
        });
    };
    auto& previous = emplace<ui::IconButton>(ui::Icon::chevron_left);
    previous.set_accessible_name("Previous " + noun);
    step(previous, -1);
    step(emplace<ui::Button>("Today"), 0);
    auto& next = emplace<ui::IconButton>(ui::Icon::chevron_right);
    next.set_accessible_name("Next " + noun);
    step(next, 1);
    text_ = &emplace<ui::Label>("", ui::TextRole::heading);
}

/// The time has an effect only for a hard start.
StartFields::StartFields(app::Form& form, StartMode mode, std::string at, std::string hint)
    : mode_(&form.add_choice("Start", {"Soft: after the item before it", "Hard: at its time"},
                             mode == StartMode::hard ? 1 : 0)),
      at_(&form.add_text("Time", std::move(at), std::move(hint))) {
    at_->set_enabled(mode == StartMode::hard);
    mode_->on_change([field = at_](usize selected) { field->set_enabled(selected == 1); });
}

/// The order of the options is the order of the enumeration.
StartMode StartFields::mode() const noexcept {
    return mode_->selected() == 1 ? StartMode::hard : StartMode::soft;
}

/// All the kinds that do not come from the library are in the list.
LiveFields::LiveFields(app::Form& form, ItemKind kind, std::string title, std::string source)
    : kind_(&form.add_choice("Kind", {"Live source", "Graphic over the item before it"},
                             kind == ItemKind::graphic ? 1 : 0)),
      title_(&form.add_text("Title", std::move(title))),
      source_(&form.add_text("Source", std::move(source), "Studio 1, or the name of a template")) {}

/// The second option is the graphic.
ItemKind LiveFields::kind() const noexcept {
    return kind_->selected() == 1 ? ItemKind::graphic : ItemKind::live;
}

/// The playout finds the source by its name.
std::string LiveFields::problem() const {
    return source().empty() ? "Type the name of the source." : std::string();
}

/// Looks for each word in the texts of each item. It stops when the list is full.
std::vector<usize> find_items(const std::vector<MediaItem>& library, std::string_view words, usize most) {
    std::vector<std::string> parts;
    const std::string wanted = text::ascii_lower(words);
    for (usize from = 0; from < wanted.size();) {
        const usize to = std::min(wanted.find(' ', from), wanted.size());
        if (to > from) {
            parts.push_back(wanted.substr(from, to - from));
        }
        from = to + 1;
    }
    std::vector<usize> found;
    std::string all;
    for (usize i = 0; i < library.size() && found.size() < most; ++i) {
        const MediaItem& item = library[i];
        all.clear();
        for (const std::string* part : {&item.title, &item.artist, &item.album, &item.category}) {
            all.append(*part).push_back('\n');
        }
        std::ranges::transform(all, all.begin(), [](char c) { return text::ascii_lower(c); });
        if (std::ranges::all_of(parts, [&all](const std::string& p) { return all.find(p) != std::string::npos; })) {
            found.push_back(i);
        }
    }
    return found;
}

/// Shows the first items at the start.
ItemPicker::ItemPicker(ui::Root& root, std::string title, std::string save_label, Library library, ChannelClock clock,
                       OnPick pick)
    : SaveDialog(std::move(title), 640.0F, std::move(save_label)),
      library_(std::move(library)),
      clock_(std::move(clock)),
      pick_(std::move(pick)) {
    auto& field = content().emplace<ui::TextField>("", "Search the library");
    field.set_accessible_name("Search");
    field.on_change([this](const std::string& text) { search(text); });
    table_ =
        &content().emplace<StateTable>(root, "Library",
                                       std::vector{free_column("Item", 240), fixed_column("Kind", 96),
                                                   fixed_column("Category", 120), fixed_column("Length", 96, true)});
    table_->set_fixed_size({0, 300});
    count_ = &content().emplace<ui::Label>("", ui::TextRole::caption);
    search("");
}

/// Selects the first row, so that Enter takes the best match.
void ItemPicker::search(std::string_view words) {
    found_ = find_items(*library_, words, max_found);
    std::vector<StateRow> rows;
    rows.reserve(found_.size());
    for (const usize index : found_) {
        const MediaItem& item = (*library_)[index];
        rows.push_back({title_of(item), kind_name(item.kind), item.category, clock_.length(item.length_ms)});
    }
    table_->select_next(0);
    table_->show(std::move(rows));
    count_->set_text(found_.size() == max_found ? "The first " + std::to_string(max_found) + " items"
                                                : count_text(found_.size(), "item"));
}

/// The dialog stays open while no item is selected.
std::string ItemPicker::save() {
    const auto row = table_->row();
    if (!row) {
        return "Select an item.";
    }
    pick_((*library_)[found_[*row]]);
    return {};
}

}  // namespace dc::broadcast_ui

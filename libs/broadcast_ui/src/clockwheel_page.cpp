// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/clockwheel_page.hpp>

#include <deckcast/broadcast_ui/station_text.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace dc::broadcast_ui {

using broadcast::CategoryWeight;
using broadcast::ClockSlot;
using broadcast::Clockwheel;
using broadcast::ItemKind;
using broadcast::PlanPart;
using broadcast::SlotKind;
using broadcast::StartMode;
using ui::ColorToken;

namespace {

constexpr s64 minute_ms = 60'000;
constexpr s64 hour_ms = 60 * minute_ms;

/// The width of the column with the rules.
constexpr f32 side_width = 340;

/// The largest weight that a person can type.
constexpr u32 most_weight = 1000;

/// Gives the color of a kind of slot in the strip and in the table.
ColorToken color_of_kind(SlotKind kind) noexcept {
    constexpr std::array<ColorToken, 4> colors{ColorToken::accent, ColorToken::meter_mid, ColorToken::meter_low,
                                               ColorToken::text};
    return colors[static_cast<usize>(kind) % colors.size()];
}

/// Gives a time after the full hour as ":07:30".
std::string offset_text(s64 offset_ms) {
    const s64 seconds = offset_ms / 1000;
    const auto two = [](s64 value) { return (value < 10 ? "0" : "") + std::to_string(value); };
    return ":" + two(seconds / 60) + (seconds % 60 != 0 ? ":" + two(seconds % 60) : "");
}

/// Reads a time after the full hour: ":30", "30", "30:15" or ":30:15".
std::optional<s64> parse_offset(std::string_view text) {
    if (text.starts_with(':')) {
        text.remove_prefix(1);
    }
    const auto time = app::WallClock().parse("00:" + std::string(text) + (text.find(':') == text.npos ? ":00" : ""), 0);
    return time && *time < hour_ms ? time : std::nullopt;
}

/// Reads a number from 0 to a limit.
std::optional<u32> parse_number(std::string_view text, u32 most) {
    u32 value = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && stop == end && value <= most ? std::optional(value) : std::nullopt;
}

/// The length and the start of a slot, which all the dialogs have.
class SlotFields {
public:
    /// Adds the fields to a form.
    SlotFields(app::Form& form, const ClockSlot& slot, const ChannelClock& clock)
        : clock_(clock),
          length_(&form.add_text("Length", slot.length_ms > 0 ? clock.length(slot.length_ms) : "", "To the end")),
          start_(form, slot.start, offset_text(slot.offset_ms), ":30") {}

    /// Writes the fields to a slot. Gives a text for the person when a field is not correct, or an empty text.
    [[nodiscard]] std::string read(ClockSlot& slot) const {
        const auto length = clock_.parse_length(length_->text());
        if (!length && !(slot.secondary() && length_->text().empty())) {
            return "Type a length, for example 3:30.";
        }
        slot.length_ms = length.value_or(0);
        slot.start = slot.secondary() ? StartMode::soft : start_.mode();
        if (slot.start == StartMode::hard) {
            const auto offset = parse_offset(start_.at());
            if (!offset) {
                return "Type the minute of the hour, for example :30.";
            }
            slot.offset_ms = *offset;
        } else if (!slot.secondary()) {
            slot.offset_ms = 0;
        }
        return {};
    }

private:
    ChannelClock clock_;
    ui::TextField* length_;
    StartFields start_;
};

/// Gives a separation rule for people, for example "after 45 min".
std::string rule_text(s64 rule_ms) {
    return rule_ms == 0 ? "no rule" : "after " + app::duration_text(rule_ms);
}

}  // namespace

/// Counts in one pass.
std::vector<CategoryInfo> categories_of(const std::vector<broadcast::MediaItem>& library) {
    std::map<std::string_view, CategoryInfo> found;
    for (const broadcast::MediaItem& item : library) {
        if (!item.category.empty()) {
            CategoryInfo& info = found[item.category];
            ++info.items;
            info.songs = info.songs || item.kind == ItemKind::song;
        }
    }
    std::vector<CategoryInfo> out;
    for (auto& [name, info] : found) {
        info.name = name;
        out.push_back(std::move(info));
    }
    return out;
}

/// Puts the clockwheel on the left and the rules on the right.
ClockwheelPage::ClockwheelPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link,
                               PageOptions options)
    : StationPage(root, column, std::move(post), link, options) {
    auto& row = content().emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    build_wheel(row);
    auto& side = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
    side.set_fixed_size({side_width, 0});
    build_rules(side);
    start();
}

/// The list of the clockwheels is at the top of the page, next to the channel.
void ClockwheelPage::build_wheel(ui::Stack& row) {
    wheels_ = &top().emplace<ui::Dropdown>(std::vector<std::string>{"No clockwheel"});
    wheels_->set_accessible_name("Clockwheel");
    wheels_->set_fixed_size({220, 0});
    wheels_->on_change([this](usize index) {
        if (index < view().plan.clockwheels.size()) {
            show_wheel(view().plan.clockwheels[index].id);
        }
    });
    add_button(top(), "New clockwheel",
               [this] { edit_wheel({.channel = view().plan.channel.id, .name = {}, .slots = {}}); });
    const auto wheel_button = [this](ui::Stack& buttons, const char* text, auto action) {
        wheel_buttons_.push_back(&add_button(buttons, text, [this, action] {
            if (const Clockwheel* shown = wheel()) {
                action(Clockwheel(*shown));
            }
        }));
    };
    wheel_button(top(), "Change the name", [this](Clockwheel shown) { edit_wheel(std::move(shown)); });
    wheel_button(top(), "Duplicate", [this](Clockwheel shown) {
        shown.id = 0;
        shown.name += " 2";
        edit_wheel(std::move(shown));
    });

    auto& body = add_panel(row, "Clockwheel", 1);
    strip_ = &body.emplace<HourStrip>();
    slots_ = &body.emplace<StateTable>(
        root_, "Slots",
        std::vector{fixed_column("Minute", 72, true), fixed_column("Slot", 120), free_column("Picks from", 180),
                    fixed_column("Start", 64), fixed_column("Length", 104, true)});
    slots_->set_flex(1);
    slots_->on_activate([this](usize slot) { edit_slot(slot); });
    slots_->on_selection_change([this] { show_buttons(); });
    total_ = &body.emplace<ui::Label>("", ui::TextRole::caption);
    auto& add = add_row(body);
    wheel_button(add, "Add from a category", [this](const Clockwheel&) { add_category_slot(); });
    wheel_button(add, "Add a fixed item", [this](const Clockwheel&) { add_fixed_slot(); });
    wheel_button(add, "Add a live item", [this](const Clockwheel&) { add_live_slot(); });
    auto& change = add_row(body);
    slot_buttons_.push_back(&add_button(change, "Change the slot", [this] {
        if (const auto slot = slots_->row()) {
            edit_slot(*slot);
        }
    }));
    slot_buttons_.push_back(&add_button(change, "Move up", [this] { move_slot(-1); }));
    slot_buttons_.push_back(&add_button(change, "Move down", [this] { move_slot(1); }));
    slot_buttons_.push_back(&add_button(change, "Remove", [this] { remove_slot(); }));
}

/// The weights and the rules are for all the clockwheels of the channel.
void ClockwheelPage::build_rules(ui::Stack& row) {
    auto& categories = add_panel(row, "Categories for an open time", 1);
    category_table_ =
        &categories.emplace<StateTable>(root_, "Categories",
                                        std::vector{free_column("Category", 100), fixed_column("Weight", 62, true),
                                                    fixed_column("Share", 58, true), fixed_column("Items", 62, true)});
    category_table_->set_flex(1);
    category_table_->on_activate([this](usize category) { edit_weight(category); });
    add_button(add_row(categories), "Change the weight", [this] {
        if (const auto category = category_table_->row()) {
            edit_weight(*category);
        }
    });
    auto& rules = add_panel(row, "Rotation rules", 0);
    rules_ = &rules.emplace<ui::Label>("", ui::TextRole::caption);
    rules_->set_wrap(true);
    add_button(add_row(rules), "Change the rules", [this] { edit_rules(); });
}

/// The rows of the clockwheel before it have no meaning, so no row is selected.
void ClockwheelPage::show_wheel(broadcast::ClockwheelId wheel) {
    wheel_ = wheel;
    slots_->select(root_.context(), ui::RowList::no_row);
    show_slots();
    relayout();
}

/// Looks in the plan.
const Clockwheel* ClockwheelPage::wheel() const {
    return view().clockwheel(wheel_);
}

/// Shows the usual clockwheel of the channel at the start.
void ClockwheelPage::show_view() {
    read_library();
    const auto& wheels = view().plan.clockwheels;
    if (const auto added = std::ranges::find(wheels, new_name_, &Clockwheel::name);
        !new_name_.empty() && added != wheels.end()) {
        wheel_ = added->id;
        new_name_.clear();
    }
    if (wheel() == nullptr) {
        wheel_ = view().clockwheel(view().plan.rules.clockwheel) != nullptr ? view().plan.rules.clockwheel
                 : wheels.empty()                                           ? 0
                                                                            : wheels.front().id;
    }
    show_slots();
    show_rules();
}

/// Compares only the address, because a library does not change.
void ClockwheelPage::read_library() {
    if (Library present = link().library(); present != library_) {
        library_ = std::move(present);
        categories_ = categories_of(*library_);
    }
}

/// Finds the item in the library for a slot that is always the same.
std::string ClockwheelPage::source_text(const ClockSlot& slot) const {
    switch (slot.kind) {
        case SlotKind::category:
        case SlotKind::fill: return slot.category;
        case SlotKind::item: {
            const auto item = std::ranges::find(*library_, slot.media, &broadcast::MediaItem::id);
            return item != library_->end() ? title_of(*item) : "An item that is not in the library";
        }
        case SlotKind::source: break;
    }
    return title_text(slot.title, {}, slot.source);
}

/// A graphic is over the slot before it, so it is only in the table.
void ClockwheelPage::show_slots() {
    std::vector<std::string> names;
    usize selected = 0;
    for (const Clockwheel& w : view().plan.clockwheels) {
        if (w.id == wheel_) {
            selected = names.size();
        }
        names.push_back(w.name + (w.id == view().plan.rules.clockwheel ? " (usual)" : ""));
    }
    if (names.empty()) {
        names.emplace_back("No clockwheel");
    }
    wheels_->set_options(std::move(names));
    wheels_->set_selected(selected);

    std::vector<StateRow> rows;
    std::vector<HourPart> parts;
    s64 end_ms = 0;
    s64 open_ms = 0;
    s64 over_ms = 0;
    // A slot that starts after the end of the slot before it leaves an open time. The other way around, it cuts.
    const auto start_at = [&](s64 at_ms) {
        open_ms += std::max<s64>(0, at_ms - end_ms);
        over_ms += std::max<s64>(0, end_ms - at_ms);
    };
    const Clockwheel* shown = wheel();
    if (shown != nullptr) {
        const std::vector<s64> offsets = broadcast::nominal_offsets(*shown);
        for (usize i = 0; i < shown->slots.size(); ++i) {
            const ClockSlot& slot = shown->slots[i];
            const std::string source = source_text(slot);
            const std::string kind = slot.kind == SlotKind::source ? kind_name(slot.item) : name_of(slot.kind);
            const bool hard = slot.start == StartMode::hard;
            rows.push_back(
                {offset_text(offsets[i]),
                 {(slot.secondary() ? "+ " : "") + kind, color_of_kind(slot.kind)},
                 source,
                 {slot.secondary() ? "" : name_of(slot.start), hard ? ColorToken::meter_mid : ColorToken::text_muted},
                 slot.length_ms > 0 ? clock().length(slot.length_ms) : "To the end"});
            // The strip has a part for each row, so that the numbers agree.
            parts.push_back(
                {slot.secondary() ? hour_ms : offsets[i], slot.length_ms, source, color_of_kind(slot.kind), hard});
            if (!slot.secondary()) {
                start_at(offsets[i]);
                end_ms = offsets[i] + slot.length_ms;
            }
        }
    }
    slots_->show(std::move(rows));
    strip_->show(std::move(parts));
    start_at(hour_ms);
    std::string fit = open_ms > 0 ? "Songs of the categories fill " + clock().length(open_ms) + " of the hour."
                                  : "The slots fill the hour.";
    if (over_ms > 0) {
        fit += " Some slots are " + clock().length(over_ms) +
               " too long, so the last songs before the next slot are left out.";
    }
    total_->set_text(
        shown != nullptr ? fit : "A clockwheel gives the items of each hour. Select New clockwheel to make one.");
    show_buttons();
}

/// A channel without weights uses all the categories with songs. The table then shows the weight 1 for them.
void ClockwheelPage::show_rules() {
    const broadcast::ChannelRules& rules = view().plan.rules;
    weights_ = rules.weights;
    for (const CategoryInfo& info : categories_) {
        if (std::ranges::find(weights_, info.name, &CategoryWeight::category) == weights_.end()) {
            weights_.push_back({info.name, rules.weights.empty() && info.songs ? 1U : 0U});
        }
    }
    u64 sum = 0;
    for (const CategoryWeight& w : weights_) {
        sum += w.weight;
    }
    std::vector<StateRow> rows;
    for (const CategoryWeight& w : weights_) {
        const auto info = std::ranges::find(categories_, w.category, &CategoryInfo::name);
        const usize items = info != categories_.end() ? info->items : 0;
        const u64 share = sum > 0 ? (w.weight * 100ULL + sum / 2) / sum : 0;
        const std::optional<ColorToken> color = w.weight == 0 ? std::optional(ColorToken::text_muted)
                                                : items == 0  ? std::optional(ColorToken::meter_mid)
                                                              : std::nullopt;
        rows.push_back({{w.category, color},
                        {std::to_string(w.weight), color},
                        {w.weight == 0 ? "-" : std::to_string(share) + "%", color},
                        {std::to_string(items), color}});
    }
    category_table_->show(std::move(rows));
    const broadcast::SeparationRules& s = rules.separation;
    const Clockwheel* usual = view().clockwheel(rules.clockwheel);
    rules_->set_text("Same artist: " + rule_text(s.artist_ms) + "\nSame title: " + rule_text(s.title_ms) +
                     "\nSame album: " + rule_text(s.album_ms) + "\nSame item: " + rule_text(s.track_ms) +
                     "\nUsual clockwheel: " + (usual != nullptr ? usual->name : std::string("none")));
}

/// The strip marks the same slot as the table.
void ClockwheelPage::show_buttons() {
    const auto slot = slots_->row();
    for (ui::Button* button : wheel_buttons_) {
        button->set_enabled(wheel() != nullptr);
    }
    for (ui::Button* button : slot_buttons_) {
        button->set_enabled(slot.has_value());
    }
    strip_->select(slot);
    root_.context().invalidate();
}

/// The first clockwheel of a channel becomes its usual one.
void ClockwheelPage::edit_wheel(Clockwheel wheel) {
    auto dialog = std::make_unique<app::FormDialog>(wheel.id == 0 ? "New clockwheel" : "Change the clockwheel");
    auto& name = dialog->form().add_text("Name", wheel.name, "Daytime");
    dialog->on_save([this, wheel, &name]() mutable -> std::string {
        wheel.name = name.text();
        if (wheel.name.empty()) {
            return "Type a name.";
        }
        if (wheel.id != 0) {
            save(wheel);
            return {};
        }
        if (std::ranges::find(view().plan.clockwheels, wheel.name, &Clockwheel::name) !=
            view().plan.clockwheels.end()) {
            return "A clockwheel already has this name.";
        }
        new_name_ = wheel.name;
        edit([wheel, rules = view().plan.rules](Station& station, StationSelection&) mutable -> Result<void> {
            const auto id = station.plans->save(wheel);
            if (!id || rules.clockwheel != 0) {
                return id ? Result<void>{} : Result<void>{id.error()};
            }
            rules.clockwheel = id.value();
            const auto saved = station.plans->save(rules);
            return saved ? Result<void>{} : Result<void>{saved.error()};
        });
        return {};
    });
    if (wheel.id != 0) {
        dialog->form().add_note("After Remove, the shows with this clockwheel use the usual one of the channel.");
        dialog->on_remove([this, id = wheel.id] { remove(PlanPart::clockwheel, id); });
    }
    open_dialog(std::move(dialog));
}

/// Each kind of slot has its own dialog.
void ClockwheelPage::edit_slot(usize row) {
    const Clockwheel* shown = wheel();
    if (shown == nullptr || row >= shown->slots.size()) {
        return;
    }
    const ClockSlot& slot = shown->slots[row];
    switch (slot.kind) {
        case SlotKind::category:
        case SlotKind::fill: open_category_slot(row, slot); break;
        case SlotKind::item: open_fixed_slot(row, slot); break;
        case SlotKind::source: open_live_slot(row, slot); break;
    }
}

/// A new slot goes to the end of the hour, or after the selected slot.
void ClockwheelPage::add_category_slot() {
    open_category_slot(ui::RowList::no_row, {});
}

/// Selects the item first, then the times.
void ClockwheelPage::add_fixed_slot() {
    open_dialog(std::make_unique<ItemPicker>(root_, "Add a fixed item", "Select", link().library(), clock(),
                                             [this](const broadcast::MediaItem& media) {
                                                 ClockSlot slot;
                                                 slot.kind = SlotKind::item;
                                                 slot.media = media.id;
                                                 slot.length_ms = media.length_ms;
                                                 save_slot(ui::RowList::no_row, std::move(slot));
                                             }));
}

/// A live slot is ten minutes long at first.
void ClockwheelPage::add_live_slot() {
    ClockSlot slot;
    slot.kind = SlotKind::source;
    slot.length_ms = 10 * minute_ms;
    open_live_slot(ui::RowList::no_row, std::move(slot));
}

/// Shows a category that is no longer in the library too.
void ClockwheelPage::open_category_slot(usize row, ClockSlot slot) {
    std::vector<std::string> names;
    for (const CategoryInfo& info : categories_) {
        names.push_back(info.name);
    }
    if (!slot.category.empty() && std::ranges::find(names, slot.category) == names.end()) {
        names.push_back(slot.category);
    }
    if (names.empty()) {
        show_notice(ui::NoticeKind::info, "The library has no categories",
                    "Give the items of the library a category first.");
        return;
    }
    auto dialog = std::make_unique<app::FormDialog>("Slot from a category");
    app::Form& form = dialog->form();
    const auto found = static_cast<usize>(std::ranges::find(names, slot.category) - names.begin());
    auto& category = form.add_choice("Category", names, found < names.size() ? found : 0);
    auto& amount = form.add_choice("Items", {"One item", "Fill the length"}, slot.kind == SlotKind::fill ? 1 : 0);
    const SlotFields fields(form, slot, clock());
    form.add_note("The length of one item is an estimate. The rundown uses the real length.");
    dialog->on_save([this, row, slot, names, fields, &category, &amount]() mutable -> std::string {
        slot.kind = amount.selected() == 1 ? SlotKind::fill : SlotKind::category;
        slot.category = names[category.selected()];
        std::string problem = fields.read(slot);
        if (problem.empty()) {
            save_slot(row, slot);
        }
        return problem;
    });
    open_slot_dialog(row, std::move(dialog));
}

/// The item itself does not change: a person adds a new slot for a different item.
void ClockwheelPage::open_fixed_slot(usize row, ClockSlot slot) {
    auto dialog = std::make_unique<app::FormDialog>("Slot with a fixed item");
    dialog->form().add_note(source_text(slot));
    const SlotFields fields(dialog->form(), slot, clock());
    dialog->on_save([this, row, slot, fields]() mutable -> std::string {
        std::string problem = fields.read(slot);
        if (problem.empty()) {
            save_slot(row, slot);
        }
        return problem;
    });
    open_slot_dialog(row, std::move(dialog));
}

/// The start mode has no effect on a graphic.
void ClockwheelPage::open_live_slot(usize row, ClockSlot slot) {
    auto dialog = std::make_unique<app::FormDialog>("Slot with a live item");
    app::Form& form = dialog->form();
    const LiveFields live(form, slot.item, slot.title, slot.source);
    const SlotFields fields(form, slot, clock());
    dialog->on_save([this, row, slot, live, fields]() mutable -> std::string {
        slot.item = live.kind();
        slot.title = live.title();
        slot.source = live.source();
        std::string problem = live.problem();
        if (problem.empty()) {
            problem = fields.read(slot);
        }
        if (problem.empty()) {
            save_slot(row, slot);
        }
        return problem;
    });
    open_slot_dialog(row, std::move(dialog));
}

/// A new slot has nothing to remove.
void ClockwheelPage::open_slot_dialog(usize row, std::unique_ptr<app::FormDialog> dialog) {
    if (row != ui::RowList::no_row) {
        dialog->on_remove([this, row] {
            change_slots([row](std::vector<ClockSlot>& slots) {
                slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(row));
            });
        });
    }
    open_dialog(std::move(dialog));
}

/// A new slot goes after the selected one, or to the end.
void ClockwheelPage::save_slot(usize row, ClockSlot slot) {
    const Clockwheel* shown = wheel();
    if (shown == nullptr) {
        return;
    }
    if (row < shown->slots.size()) {
        change_slots([&](std::vector<ClockSlot>& slots) { slots[row] = std::move(slot); });
        return;
    }
    const usize place = slots_->row() ? *slots_->row() + 1 : shown->slots.size();
    slots_->select_next(place);
    change_slots([&](std::vector<ClockSlot>& slots) {
        slots.insert(slots.begin() + static_cast<std::ptrdiff_t>(place), std::move(slot));
    });
}

/// Compares the slots in the store with those on the screen, in the same work as the change.
void ClockwheelPage::change_slots(const std::function<void(std::vector<ClockSlot>&)>& change) {
    const Clockwheel* shown = wheel();
    if (shown == nullptr) {
        return;
    }
    Clockwheel changed = *shown;
    change(changed.slots);
    edit([old = shown->slots, changed](Station& station, StationSelection&) -> Result<void> {
        const auto plan = station.plans->plan(changed.channel);
        if (!plan) {
            return plan.error();
        }
        const auto& wheels = plan.value().clockwheels;
        const auto present = std::ranges::find(wheels, changed.id, &Clockwheel::id);
        if (present == wheels.end() || present->slots != old) {
            return fail(ErrorCode::conflict, "The clockwheel changed at the same time. Try again.");
        }
        const auto saved = station.plans->save(changed);
        return saved ? Result<void>{} : Result<void>{saved.error()};
    });
}

/// Exchanges two slots. The selection goes with the slot.
void ClockwheelPage::move_slot(int by) {
    const auto row = slots_->row();
    const Clockwheel* shown = wheel();
    if (!row || shown == nullptr || (by < 0 ? *row == 0 : *row + 1 >= shown->slots.size())) {
        return;
    }
    const usize other = by < 0 ? *row - 1 : *row + 1;
    slots_->select_next(other);
    change_slots([&](std::vector<ClockSlot>& slots) { std::swap(slots[*row], slots[other]); });
}

/// The next slot gets the selection.
void ClockwheelPage::remove_slot() {
    if (const auto row = slots_->row()) {
        change_slots(
            [&](std::vector<ClockSlot>& slots) { slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(*row)); });
    }
}

/// The first change saves the weights of all the rows, because a list with only one row would use only that one.
void ClockwheelPage::edit_weight(usize row) {
    if (row >= weights_.size()) {
        return;
    }
    auto dialog = std::make_unique<app::FormDialog>("Weight of " + weights_[row].category, 420.0F);
    auto& weight = dialog->form().add_text("Weight", std::to_string(weights_[row].weight), "0 to 1000");
    dialog->form().add_note("A category with the weight 4 plays four times as often as one with 1. 0 never plays it.");
    dialog->on_save([this, weights = weights_, row, &weight]() mutable -> std::string {
        const auto value = parse_number(weight.text(), most_weight);
        if (!value) {
            return "Type a number from 0 to 1000.";
        }
        weights[row].weight = *value;
        std::erase_if(weights, [](const CategoryWeight& w) { return w.weight == 0; });
        if (weights.empty()) {
            return "At least one category must have a weight.";
        }
        broadcast::ChannelRules rules = view().plan.rules;
        rules.weights = std::move(weights);
        save(std::move(rules));
        return {};
    });
    open_dialog(std::move(dialog));
}

/// The rules are in minutes, because a shorter rule has no use.
void ClockwheelPage::edit_rules() {
    broadcast::ChannelRules rules = view().plan.rules;
    auto dialog = std::make_unique<app::FormDialog>("Rotation rules");
    app::Form& form = dialog->form();
    std::vector<std::string> names{"None"};
    std::vector<broadcast::ClockwheelId> ids{0};
    for (const Clockwheel& w : view().plan.clockwheels) {
        names.push_back(w.name);
        ids.push_back(w.id);
    }
    const auto usual = static_cast<usize>(std::ranges::find(ids, rules.clockwheel) - ids.begin());
    auto& wheel = form.add_choice("Usual clockwheel", std::move(names), usual < ids.size() ? usual : 0);
    form.add_heading("Minutes until the same one can play again");
    // The order is that of the members below.
    constexpr std::array labels{"Artist", "Title", "Album", "Item"};
    const std::array members{&broadcast::SeparationRules::artist_ms, &broadcast::SeparationRules::title_ms,
                             &broadcast::SeparationRules::album_ms, &broadcast::SeparationRules::track_ms};
    std::array<ui::TextField*, labels.size()> fields{};
    for (usize i = 0; i < labels.size(); ++i) {
        fields[i] =
            &form.add_text(labels[i], std::to_string(rules.separation.*members[i] / minute_ms), "0 for no rule");
    }
    dialog->on_save([this, rules, ids, members, fields, &wheel]() mutable -> std::string {
        constexpr u32 week_minutes = 7 * 24 * 60;
        for (usize i = 0; i < members.size(); ++i) {
            const auto minutes = parse_number(fields[i]->text(), week_minutes);
            if (!minutes) {
                return "Type the minutes as a number, for example 45.";
            }
            rules.separation.*members[i] = *minutes * minute_ms;
        }
        rules.clockwheel = ids[wheel.selected()];
        save(rules);
        return {};
    });
    open_dialog(std::move(dialog));
}

}  // namespace dc::broadcast_ui

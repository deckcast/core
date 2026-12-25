// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/rundown_page.hpp>

#include <deckcast/broadcast/rundown_edit.hpp>
#include <deckcast/broadcast_ui/station_text.hpp>

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace dc::broadcast_ui {

using broadcast::AsRunEntry;
using broadcast::AsRunState;
using broadcast::ItemKind;
using broadcast::RundownItem;
using broadcast::StartMode;
using ui::ColorToken;

namespace {

/// The length of a new live item.
constexpr s64 live_ms = 10 * 60'000;

/// The states of the items, from the log of the day.
class PlayedItems {
public:
    /// Makes an index by the planned start.
    explicit PlayedItems(const std::vector<AsRunEntry>& log) {
        for (const AsRunEntry& entry : log) {
            if (entry.planned_ms != 0) {
                by_start_.emplace(entry.planned_ms, &entry);
            }
        }
    }

    /// Gives the entry of an item, or nullptr. A graphic can have the same start as its item.
    [[nodiscard]] const AsRunEntry* find(const RundownItem& item) const {
        const auto [from, to] = by_start_.equal_range(item.starts_ms);
        const auto found = std::find_if(from, to, [&item](const auto& entry) {
            return entry.second->kind == item.kind && entry.second->media == item.media;
        });
        return found == to ? nullptr : found->second;
    }

private:
    std::unordered_multimap<s64, const AsRunEntry*> by_start_;
};

/// Gives the error for an item that a different program changed.
Error changed_meanwhile() {
    return fail(ErrorCode::conflict, "The rundown changed at the same time. Try again.");
}

}  // namespace

/// Puts the buttons below the table.
RundownPage::RundownPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options)
    : DayPage(root, column, std::move(post), link, options) {
    top().emplace<ui::Spacer>();
    add_button(top(), "Make the rundown", [this] {
        show_notice(ui::NoticeKind::error, "");
        this->link().make_rundown(failed());
    });
    auto& body = add_panel(content(), "Rundown", 1);
    table_ = &body.emplace<StateTable>(
        root, "Rundown",
        std::vector{fixed_column("Start", 118, true), fixed_column("Length", 104, true), free_column("Item", 260),
                    fixed_column("Kind", 100), fixed_column("Timing", 76), fixed_column("State", 96)});
    table_->set_flex(1);
    table_->on_activate([this](usize row) { edit_item(row); });
    table_->on_selection_change([this] { show_buttons(); });
    note_ = &body.emplace<ui::Label>("", ui::TextRole::caption);
    auto& buttons = add_row(body);
    add_button(buttons, "Insert from the library", [this] { insert_media(); }, ui::ButtonKind::primary);
    add_button(buttons, "Insert a live item", [this] { insert_live(); });
    item_buttons_.push_back(&add_button(buttons, "Change the item", [this] {
        if (const auto row = table_->row()) {
            edit_item(*row);
        }
    }));
    move_buttons_.push_back(&add_button(buttons, "Move up", [this] { move_selected(-1); }));
    move_buttons_.push_back(&add_button(buttons, "Move down", [this] { move_selected(1); }));
    item_buttons_.push_back(&add_button(buttons, "Remove", [this] { remove_selected(); }));
    buttons.emplace<ui::Spacer>();
    summary_ = &buttons.emplace<ui::Label>("", ui::TextRole::caption);
    start();
}

/// The program calls it at each start of an item.
void RundownPage::set_on_air(std::optional<s64> starts_ms) {
    on_air_ = starts_ms;
    if (view().has_channel()) {
        show_time(link().now());
    }
}

/// Shows some of the next items too.
void RundownPage::go_to_present() {
    constexpr usize next_items = 8;
    if (present_) {
        table_->scroll_to_row(root_.context(), std::min(*present_ + next_items, view().rundown.size() - 1));
        table_->select(root_.context(), *present_);
    }
}

/// Prefers what the program says.
std::optional<usize> RundownPage::present_row(s64 now_ms) const {
    const auto& items = view().rundown;
    const auto found = std::ranges::find_if(items, [&](const RundownItem& i) {
        return !i.secondary() && (on_air_ ? i.starts_ms == *on_air_ : i.starts_ms <= now_ms && now_ms < i.ends_ms);
    });
    return found == items.end() ? std::nullopt : std::optional(static_cast<usize>(found - items.begin()));
}

/// Goes to the present item one time for each day, and then leaves the table where the person puts it.
void RundownPage::show_view() {
    DayPage::show_view();
    present_ = present_row(link().now());
    show_rows();
    if (shown_day_ != view().day && !view().rundown.empty()) {
        shown_day_ = view().day;
        go_to_present();
    }

    const auto& items = view().rundown;
    const auto main_items = std::ranges::count_if(items, [](const RundownItem& i) { return !i.secondary(); });
    summary_->set_text(count_text(static_cast<usize>(main_items), "item") +
                       (items.empty() ? "" : " until " + clock().start(items.back().ends_ms)));
    std::vector<broadcast::RundownProblem> problems = view().problems;
    for (const auto& gap : broadcast::find_gaps(items)) {
        // The problems of a new rundown already have its gaps.
        if (std::ranges::none_of(problems, [&gap](const auto& p) { return p.from_ms == gap.from_ms; })) {
            problems.push_back(gap);
        }
    }
    std::ranges::stable_sort(problems, {}, &broadcast::RundownProblem::from_ms);
    note_->set_text(items.empty() ? "This day has no rundown. Select Make the rundown, or insert the first item."
                                  : problems_text(problems, clock()));
    note_->set_visible(!note_->text().empty());
    show_buttons();
}

/// Fills the table again only when the next item starts.
void RundownPage::show_time(s64 now_ms) {
    if (const auto present = present_row(now_ms); present != present_) {
        present_ = present;
        show_rows();
        show_buttons();
    }
}

/// A graphic has a mark before its title and the time after the start of its item.
void RundownPage::show_rows() {
    const PlayedItems played(view().as_run);
    std::vector<StateRow> rows;
    rows.reserve(view().rundown.size());
    s64 item_start = 0;
    for (usize i = 0; i < view().rundown.size(); ++i) {
        const RundownItem& item = view().rundown[i];
        const AsRunEntry* entry = played.find(item);
        const bool present = present_ == i;
        std::optional<ColorToken> color = present                                ? std::optional(ColorToken::accent)
                                          : entry != nullptr || item.secondary() ? std::optional(ColorToken::text_muted)
                                                                                 : std::nullopt;
        const bool failed = entry != nullptr && entry->state == AsRunState::failed;
        const std::string state = present            ? "On air"
                                  : entry != nullptr ? capitalized(broadcast::name_of(entry->state))
                                                     : std::string();
        const bool hard = item.start == StartMode::hard;
        if (!item.secondary()) {
            item_start = item.starts_ms;
        }
        rows.push_back(
            {{item.secondary() ? "+" + clock().length(item.starts_ms - item_start) : clock().start(item.starts_ms),
              color},
             {clock().length(item.ends_ms - item.starts_ms), color},
             {(item.secondary() ? "    + " : "") + title_of(item), color},
             {kind_name(item.kind), color},
             {item.secondary() ? "" : name_of(item.start),
              hard ? std::optional(ColorToken::meter_mid) : std::optional(ColorToken::text_muted)},
             {state, failed ? std::optional(ColorToken::meter_high) : color}});
    }
    table_->show(std::move(rows));
}

/// An item that started stays as it is.
void RundownPage::show_buttons() {
    const RundownItem* item = selected();
    const bool can_change = item != nullptr && item->starts_ms > link().now();
    for (ui::Button* button : item_buttons_) {
        button->set_enabled(can_change);
    }
    for (ui::Button* button : move_buttons_) {
        button->set_enabled(can_change && !item->secondary());
    }
    root_.context().invalidate();
}

/// Uses the row of the table.
const RundownItem* RundownPage::selected() const {
    const auto row = table_->row();
    return row && *row < view().rundown.size() ? &view().rundown[*row] : nullptr;
}

/// Compares the whole item, because a database can use the key of a removed item again.
void RundownPage::change_item(const RundownItem& item,
                              std::function<Result<usize>(std::vector<RundownItem>&, usize)> change) {
    show_notice(ui::NoticeKind::error, "");
    link().edit_rundown(
        [item, change = std::move(change), now = link().now()](std::vector<RundownItem>& items) -> Result<usize> {
            const auto found = std::ranges::find(items, item);
            if (found == items.end()) {
                return changed_meanwhile();
            }
            if (found->starts_ms <= now) {
                return fail(ErrorCode::conflict, "\"" + title_of(*found) + "\" started before the change.");
            }
            return change(items, static_cast<usize>(found - items.begin()));
        },
        failed());
}

/// The new item goes after the graphics of the selected item. After an item that is over, the next item that did not
/// start is the place.
void RundownPage::insert(RundownItem item) {
    const RundownItem* after = selected();
    const std::optional<RundownItem> place = after != nullptr ? std::optional(*after) : std::nullopt;
    show_notice(ui::NoticeKind::error, "");
    link().edit_rundown(
        [item = std::move(item), place, now = link().now()](std::vector<RundownItem>& items) -> Result<usize> {
            usize index = items.size();
            if (place) {
                const auto found = std::ranges::find(items, *place);
                if (found == items.end()) {
                    return changed_meanwhile();
                }
                index = static_cast<usize>(found - items.begin());
                index = item.secondary() ? index + 1 : broadcast::end_of_group(items, index);
            }
            if (item.secondary() && index == 0) {
                return fail(ErrorCode::invalid_argument, "Select the item that gets the graphic.");
            }
            while (!item.secondary() && index < items.size() && items[index].starts_ms <= now) {
                ++index;
            }
            return broadcast::insert_item(items, item, index);
        },
        failed());
    table_->select_next(table_->row().value_or(view().rundown.size()) + 1);
}

/// Copies the texts, because the library can change later.
void RundownPage::insert_media() {
    open_dialog(std::make_unique<ItemPicker>(root_, "Insert from the library", "Insert", link().library(), clock(),
                                             [this](const broadcast::MediaItem& media) {
                                                 RundownItem item;
                                                 item.kind = media.kind;
                                                 item.media = media.id;
                                                 item.title = media.title;
                                                 item.artist = media.artist;
                                                 item.album = media.album;
                                                 item.ends_ms = media.length_ms;
                                                 insert(std::move(item));
                                             }));
}

/// The start time is only for a hard start.
void RundownPage::insert_live() {
    auto dialog = std::make_unique<app::FormDialog>("Insert a live item", 520.0F, "Insert");
    app::Form& form = dialog->form();
    const LiveFields live(form, ItemKind::live, {}, {});
    auto& length = form.add_text("Length", clock().length(live_ms));
    const RundownItem* after = selected();
    const StartFields start(form, StartMode::soft, after != nullptr ? clock().start(after->ends_ms) : "", "20:00:00");
    dialog->on_save([this, live, start, &length]() -> std::string {
        const auto length_ms = clock().parse_length(length.text());
        const auto at_ms = clock().parse_start(start.at(), view().day);
        if (std::string problem = live.problem(); !problem.empty()) {
            return problem;
        }
        if (!length_ms) {
            return "Type a length, for example " + clock().length(live_ms) + ".";
        }
        RundownItem item;
        item.kind = live.kind();
        item.title = live.title();
        item.source = live.source();
        if (start.mode() == StartMode::hard && !item.secondary()) {
            if (!at_ms || *at_ms <= link().now()) {
                return "Type a time that is not over, for example 20:00:00.";
            }
            item.start = StartMode::hard;
            item.starts_ms = *at_ms;
        }
        item.ends_ms = item.starts_ms + *length_ms;
        insert(std::move(item));
        return {};
    });
    open_dialog(std::move(dialog));
}

/// An item of the library keeps its texts and its length. A new hard time can put the item at a different place.
void RundownPage::edit_item(usize row) {
    if (row >= view().rundown.size() || view().rundown[row].starts_ms <= link().now()) {
        return;
    }
    const RundownItem item = view().rundown[row];
    const bool recorded = item.media != 0;
    auto dialog = std::make_unique<app::FormDialog>("Change the item");
    app::Form& form = dialog->form();
    std::optional<LiveFields> live;
    if (recorded) {
        form.add_note(title_of(item));
    } else {
        live.emplace(form, item.kind, item.title, item.source);
    }
    auto& length = form.add_text("Length", clock().length(item.ends_ms - item.starts_ms));
    length.set_enabled(!recorded);
    const StartFields start(form, item.start, clock().start(item.starts_ms), "20:00:00");
    dialog->on_save(
        [this, item, live, start, &length, old_at = start.at(), old_length = length.text()]() -> std::string {
            RundownItem changed = item;
            if (live) {
                if (std::string problem = live->problem(); !problem.empty()) {
                    return problem;
                }
                if (live->kind() != item.kind && (item.secondary() || live->kind() == ItemKind::graphic)) {
                    return "Insert a new item to change the kind.";
                }
                changed.title = live->title();
                changed.source = live->source();
            }
            s64 length_ms = item.ends_ms - item.starts_ms;
            if (length.text() != old_length) {
                const auto typed = clock().parse_length(length.text());
                if (!typed) {
                    return "Type a length, for example " + clock().length(live_ms) + ".";
                }
                length_ms = *typed;
            }
            changed.start = item.secondary() ? item.start : start.mode();
            if (changed.start == StartMode::hard && start.at() != old_at) {
                const auto at_ms = clock().parse_start(start.at(), view().day);
                if (!at_ms || *at_ms <= link().now()) {
                    return "Type a time that is not over, for example 20:00:00.";
                }
                changed.starts_ms = *at_ms;
            }
            changed.ends_ms = changed.starts_ms + length_ms;
            change_item(item, [changed](std::vector<RundownItem>& items, usize index) -> Result<usize> {
                return broadcast::replace_item(items, changed, index);
            });
            return {};
        });
    dialog->on_remove([this, item] { change_item(item, broadcast::remove_item); });
    open_dialog(std::move(dialog));
}

/// Exchanges two groups of items.
void RundownPage::move_selected(int by) {
    const RundownItem* item = selected();
    if (item == nullptr || item->secondary()) {
        return;
    }
    const usize row = *table_->row();
    const auto& items = view().rundown;
    const usize end = broadcast::end_of_group(items, row);
    if ((by < 0 && row == 0) || (by > 0 && end == items.size())) {
        return;
    }
    const usize before = broadcast::start_of_group_before(items, row);
    table_->select_next(by < 0 ? before : row + broadcast::end_of_group(items, end) - end);
    change_item(*item, [by, now = link().now()](std::vector<RundownItem>& all, usize index) -> Result<usize> {
        const RundownItem& other = all[broadcast::start_of_group_before(all, index)];
        if (by < 0 && other.starts_ms <= now) {
            return fail(ErrorCode::conflict, "\"" + title_of(other) + "\" started before the change.");
        }
        return broadcast::move_item(all, index, by < 0);
    });
}

/// The next item gets the selection.
void RundownPage::remove_selected() {
    if (const RundownItem* item = selected()) {
        change_item(*item, broadcast::remove_item);
    }
}

}  // namespace dc::broadcast_ui

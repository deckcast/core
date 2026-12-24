// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/view_editor.hpp>

#include <deckcast/app/page.hpp>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace dc::app {

namespace {

/// The space that the title, the buttons and the edges of the window need, in logical pixels.
constexpr f32 kDialogEdges = 170.0F;
/// The largest number of bytes in the name of a view, so that the tabs have space.
constexpr usize kMaxName = 60;

/// Gives a name that no view has: the text, or the text with a number.
std::string free_name(const std::vector<ViewDraft>& views, const std::string& text) {
    std::string name = text;
    for (int i = 2; std::ranges::any_of(views, [&](const ViewDraft& v) { return v.view.name == name; }); ++i) {
        name = text + " " + std::to_string(i);
    }
    return name;
}

/// Gives an id for a view of the user that no view has.
std::string free_id(const std::vector<ViewDraft>& views) {
    for (int i = 1;; ++i) {
        std::string id = std::string(kUserView) + std::to_string(i);
        if (std::ranges::none_of(views, [&](const ViewDraft& v) { return v.view.layout.id() == id; })) {
            return id;
        }
    }
}

/// Tells if a text has a character that is not a space.
bool has_text(const std::string& text) {
    return text.find_first_not_of(" \t") != std::string::npos;
}

}  // namespace

/// A small picture of a layout with the names of the panels.
class ViewEditor::LayoutMap final : public ui::Widget {
public:
    /// Makes the map for some panels.
    explicit LayoutMap(const std::vector<PanelName>& panels) : panels_(panels) {}

    /// Sets the layout to show.
    void set_layout(const ViewLayout& layout) { places_.assign(layout.places().begin(), layout.places().end()); }

    /// Gives Role::image.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::image; }
    /// Gives the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return "Layout of the view"; }

protected:
    /// Uses the full width.
    ui::Size measure_content(ui::Context& /*ctx*/, ui::Size available) override { return {available.width, 180}; }
    /// Paints one box for each panel on the screen.
    void paint(ui::Painter& painter, ui::Context& ctx) const override {
        const ui::Theme& t = ctx.theme();
        painter.fill_rect(bounds(), t.colors.field, t.metrics.radius);
        const ui::Rect area = bounds().inset(4);
        const auto scale = [](int unit, f32 length) {
            return static_cast<f32>(unit) * length / static_cast<f32>(kLayoutUnits);
        };
        for (const PanelName& panel : panels_) {
            const auto place = std::ranges::find(places_, panel.id, &PanelPlace::panel);
            if (place == places_.end() || !place->shown) {
                continue;
            }
            const PanelRect& p = place->rect;
            const ui::Rect box = ui::Rect{area.x + scale(p.x, area.width), area.y + scale(p.y, area.height),
                                          scale(p.width, area.width), scale(p.height, area.height)}
                                     .inset(2);
            painter.fill_rect(box, t.colors.control, 4);
            painter.stroke_rect(box.inset(0.5F), ui::Stroke{t.colors.line_strong, 1}, 4);
            const ui::TextRun& run = ctx.font().shape(panel.title, ui::TextStyle{t.metrics.caption_size});
            painter.push_clip(box.inset(4));
            painter.draw_text(run, {box.x + 6, box.y + 4 + run.ascent}, t.colors.text);
            painter.pop_clip();
        }
    }

private:
    const std::vector<PanelName>& panels_;
    std::vector<PanelPlace> places_;
};

/// Puts the list on the left, and a scroll view with the fields on the right.
ViewEditor::ViewEditor(ViewEditorData data, f32 height)
    : SaveDialog("Edit views", 820.0F, "Save"),
      data_(std::move(data)),
      rows_(std::make_shared<ui::StringTableModel>()) {
    data_.selected = std::min(data_.selected, data_.views.size() - 1);
    auto& row = content().emplace<ui::Stack>(ui::Axis::horizontal, 16.0F);
    row.set_align(ui::Align::stretch).set_fixed_size({0, height});
    auto& left = row.emplace<ui::Stack>(ui::Axis::vertical, 8.0F);
    left.set_align(ui::Align::stretch).set_fixed_size({250, 0});
    build_list(left);
    auto& view = row.emplace<ui::ScrollView>();
    view.set_flex(1);
    auto& form = view.set_content(std::make_unique<Form>(80.0F));
    form.set_padding(ui::Insets{0, 0, 14, 4});  // The scroll bar is in the space on the right.
    build_form(form);
    refresh();
}

/// Keeps the window inside a small root.
ViewEditor& ViewEditor::show(ui::Root& root, ViewEditorData data) {
    const f32 height = std::clamp(root.size().height - kDialogEdges, 160.0F, 440.0F);
    auto dialog = std::make_unique<ViewEditor>(std::move(data), height);
    auto& shown = *dialog;
    ui::Dialog::show(root.context(), std::move(dialog));
    return shown;
}

/// The buttons are in rows of two, so that the longest text fits.
void ViewEditor::build_list(ui::Stack& column) {
    list_ = &column.emplace<ui::Table>(std::vector<ui::Column>{{.title = "View", .flex = 1, .sortable = false},
                                                               {.title = "Hot key", .width = 90, .sortable = false}},
                                       rows_, ui::SelectionMode::single);
    list_->set_flex(1);
    list_->on_selection_change([this] {
        if (const auto rows = list_->selected_rows(); !refreshing_ && !rows.empty()) {
            select(rows.front());
        }
    });
    auto& buttons = column.emplace<ui::Grid>(2, 8.0F);
    new_ = &buttons.emplace<ui::Button>("New view");
    new_->on_click([this] { add_view(); });
    duplicate_ = &buttons.emplace<ui::Button>("Duplicate");
    duplicate_->on_click([this] { duplicate_view(); });
    up_ = &buttons.emplace<ui::Button>("Move up");
    up_->on_click([this] { move_view(-1); });
    down_ = &buttons.emplace<ui::Button>("Move down");
    down_->on_click([this] { move_view(1); });
    delete_ = &buttons.emplace<ui::Button>("Delete");
    delete_->on_click([this] { delete_view(); });
}

/// Each field writes its change in the draft at once.
void ViewEditor::build_form(Form& form) {
    name_ = &form.add_text("Name", {});
    name_->on_change([this](const std::string& text) {
        draft().view.name = text;
        refresh();
    });
    hot_key_ = &form.add_field<HotKeyField>("Hot key");
    hot_key_->on_change([this] {
        draft().hot_key = hot_key_->hot_key();
        refresh();
    });
    form.add_heading("Panels in this view");
    count_ = &form.add_note({});
    auto& grid = form.emplace<ui::Grid>(2, 6.0F);
    for (usize i = 0; i < data_.panels.size(); ++i) {
        auto& check = grid.emplace<ui::CheckBox>(data_.panels[i].title);
        check.on_change([this, i](bool on) { set_panel(i, on); });
        checks_.push_back(&check);
    }
    form.add_heading("Layout");
    form.add_note("Drag the panels in the view itself to change their places.");
    map_ = &form.emplace<LayoutMap>(data_.panels);
    auto& row = form.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    reset_ = &row.emplace<ui::Button>("Reset to default");
    reset_->on_click([this] {
        if (const NamedView* original = data_.original(draft().view.layout.id())) {
            draft().view.layout = original->layout;
            refresh_layout();
        }
    });
}

/// Ignores a number that is not in the list.
void ViewEditor::select(usize index) {
    if (index < data_.views.size()) {
        data_.selected = index;
        refresh();
    }
}

/// Keeps the text that the user types: a new text would move the caret.
void ViewEditor::refresh() {
    refreshing_ = true;
    std::vector<std::vector<std::string>> rows;
    for (const ViewDraft& v : data_.views) {
        rows.push_back({v.view.name, to_string(v.hot_key)});
    }
    rows_->set_rows(std::move(rows));
    if (root() != nullptr) {
        list_->rows_changed(root()->context());
        list_->select(root()->context(), data_.selected);
    } else {
        list_->preselect(data_.selected);
    }
    refreshing_ = false;

    if (name_->text() != draft().view.name) {
        name_->set_text(draft().view.name);
    }
    hot_key_->set_hot_key(draft().hot_key);
    refresh_layout();
}

/// The text shows also why a panel cannot come on the screen.
void ViewEditor::refresh_layout() {
    const ViewLayout& layout = draft().view.layout;
    usize shown = 0;
    for (usize i = 0; i < checks_.size(); ++i) {
        const bool on = layout.shows(data_.panels[i].id);
        checks_[i]->set_checked(on);
        shown += on ? usize{1} : usize{0};
    }
    count_->set_text(std::to_string(shown) + " of " + std::to_string(checks_.size()));
    map_->set_layout(layout);
    const NamedView* original = data_.original ? data_.original(layout.id()) : nullptr;
    reset_->set_enabled(original != nullptr && original->layout != layout);
    const bool space = data_.views.size() < kMaxViews;
    new_->set_enabled(space);
    duplicate_->set_enabled(space);
    delete_->set_enabled(data_.views.size() > 1);
    up_->set_enabled(data_.selected > 0);
    down_->set_enabled(data_.selected + 1 < data_.views.size());
    if (root() != nullptr) {
        relayout(*root());
    }
}

/// A view with many small panels can have no space for one more.
void ViewEditor::set_panel(usize panel, bool shown) {
    ViewLayout& layout = draft().view.layout;
    const std::string& id = data_.panels[panel].id;
    const bool changed = shown ? layout.show(id) : layout.hide(id);
    refresh_layout();
    if (!changed) {
        count_->set_text("There is no space for " + data_.panels[panel].title + ". Hide a different panel first.");
    }
}

/// Gives the first free key of Ctrl+1 to Ctrl+9.
void ViewEditor::append(std::string name, const ViewLayout& layout) {
    if (data_.views.size() >= kMaxViews) {
        return;
    }
    HotKey free;
    for (int i = 1; i <= 9 && free.empty(); ++i) {
        const HotKey key = parse_hot_key("Ctrl+" + std::to_string(i)).value();
        const bool used = std::ranges::find(data_.views, key, &ViewDraft::hot_key) != data_.views.end() ||
                          (data_.key_user && !data_.key_user(key).empty());
        free = used ? HotKey{} : key;
    }
    ViewLayout copy = layout.with_id(free_id(data_.views));
    data_.views.push_back({{free_name(data_.views, name), std::move(copy)}, free});
    select(data_.views.size() - 1);
}

/// The view has all panels, but hidden.
void ViewEditor::add_view() {
    ViewLayout empty("", {});
    for (const PanelName& p : data_.panels) {
        empty.add_hidden(p.id);
    }
    append("New view", empty);
}

/// The copy is a view of the user, so it has no default layout.
void ViewEditor::duplicate_view() {
    const NamedView from = draft().view;
    append(from.name + " copy", from.layout);
}

/// Shows the next view, or the new last view.
void ViewEditor::delete_view() {
    if (data_.views.size() < 2) {
        return;
    }
    data_.views.erase(data_.views.begin() + static_cast<std::ptrdiff_t>(data_.selected));
    select(std::min(data_.selected, data_.views.size() - 1));
}

/// The hot key moves with the view.
void ViewEditor::move_view(int step) {
    const auto to = static_cast<std::ptrdiff_t>(data_.selected) + step;
    if (to < 0 || to >= std::ssize(data_.views)) {
        return;
    }
    std::swap(data_.views[data_.selected], data_.views[static_cast<usize>(to)]);
    select(static_cast<usize>(to));
}

/// Shows the view that has the problem.
std::string ViewEditor::save() {
    std::unordered_set<std::string> names;
    std::unordered_set<u32> keys;
    for (usize i = 0; i < data_.views.size(); ++i) {
        const auto& [view, key] = data_.views[i];
        std::string problem;
        if (!has_text(view.name)) {
            problem = "Type a name for the view.";
        } else if (view.name.size() > kMaxName) {
            problem = "Type a shorter name for the view.";
        } else if (!names.insert(view.name).second) {
            problem = "Two views have the name \"" + view.name + "\".";
        } else if (!key.empty() && !keys.insert(key.code()).second) {
            problem = "Two views have the hot key " + to_string(key) + ".";
        } else if (const std::string user = !key.empty() && data_.key_user ? data_.key_user(key) : std::string();
                   !user.empty()) {
            problem = "\"" + user + "\" has the hot key " + to_string(key) + ".";
        }
        if (!problem.empty()) {
            select(i);
            return problem;
        }
    }
    data_.save(data_.views);
    return {};
}

}  // namespace dc::app

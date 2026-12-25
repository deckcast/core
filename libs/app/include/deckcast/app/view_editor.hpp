// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The window to make, change and delete the views of a PanelView.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/app/form.hpp>
#include <deckcast/app/hot_key.hpp>
#include <deckcast/app/main_window.hpp>
#include <deckcast/app/panel_view.hpp>
#include <deckcast/app/settings_window.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// One view in the editor, with its hot key.
struct ViewDraft {
    NamedView view;
    HotKey hot_key;
};

/// The data and the functions that the editor needs.
struct ViewEditorData {
    std::vector<ViewDraft> views;   ///< The views in their order. There must be one or more.
    std::vector<PanelName> panels;  ///< The panels that a view can show.
    usize selected{0};              ///< The view that the editor shows first.
    /// Gives a view as it is in the program, or nullptr.
    std::function<const NamedView*(std::string_view id)> original;
    /// Gives the label of the command, other than a view, that uses a hot key, or an empty text.
    std::function<std::string(HotKey)> key_user;
    /// Gets the views after Save.
    std::function<void(const std::vector<ViewDraft>&)> save;
};

/// The view editor: the list of views on the left, and the name, the hot key, the panels and a map of the layout on the
/// right. All changes are in a copy until the user selects Save.
class ViewEditor final : public SaveDialog {
public:
    /// Makes the window. height is the height of the content, in logical pixels.
    explicit ViewEditor(ViewEditorData data, f32 height = 440.0F);

    /// Opens the window in a root.
    static ViewEditor& show(ui::Root& root, ViewEditorData data);

    /// Gives the views with the changes of the user.
    [[nodiscard]] const std::vector<ViewDraft>& views() const noexcept { return data_.views; }
    /// Gives the number of the view on the right side.
    [[nodiscard]] usize selected() const noexcept { return data_.selected; }
    /// Shows a view on the right side.
    void select(usize index);

    /// Adds an empty view after the last view and shows it.
    void add_view();
    /// Adds a copy of the shown view and shows it.
    void duplicate_view();
    /// Deletes the shown view. The last view stays.
    void delete_view();
    /// Moves the shown view up (-1) or down (1) in the list.
    void move_view(int step);

protected:
    /// Checks the names and the hot keys, then gives the views to the program.
    std::string save() override;

private:
    class LayoutMap;

    /// Adds the list and its buttons.
    void build_list(ui::Stack& column);
    /// Adds the fields of one view.
    void build_form(Form& form);
    /// Adds a view with a new id at the end.
    void append(std::string name, const ViewLayout& layout);
    /// Writes the shown view in all fields, and the views in the list.
    void refresh();
    /// Writes the number of panels, the map and the state of the buttons.
    void refresh_layout();
    /// Shows or hides a panel in the shown view.
    void set_panel(usize panel, bool shown);
    /// Gives the shown view.
    [[nodiscard]] ViewDraft& draft() { return data_.views[data_.selected]; }

    ViewEditorData data_;
    std::shared_ptr<ui::StringTableModel> rows_;
    ui::Table* list_{nullptr};
    ui::Button* new_{nullptr};
    ui::Button* duplicate_{nullptr};
    ui::Button* delete_{nullptr};
    ui::Button* up_{nullptr};
    ui::Button* down_{nullptr};
    ui::TextField* name_{nullptr};
    HotKeyField* hot_key_{nullptr};
    ui::Label* count_{nullptr};
    std::vector<ui::CheckBox*> checks_;  ///< One for each panel.
    LayoutMap* map_{nullptr};
    ui::Button* reset_{nullptr};
    bool refreshing_{false};  ///< The editor changes the list, not the user.
};

}  // namespace dc::app

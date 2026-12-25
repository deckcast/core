// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The settings page that connects the program to its file types. MainWindow adds it for each program that gives
/// ApplicationInfo::file_types.

#include <functional>
#include <string_view>

#include <deckcast/app/settings_window.hpp>
#include <deckcast/base/file_types.hpp>

namespace dc::app {

/// The settings page with one check box that registers the file types of the program for the user.
class FileTypesPage final : public SettingsPage {
public:
    /// The name of the page.
    static constexpr std::string_view title = "File types";

    /// Makes the page. installed tells if the types are registered now, and change registers or removes them.
    FileTypesPage(FileTypeSet types, bool installed, std::function<void(bool)> change);

    /// Adds the check box and the list of the types.
    void build(Form& form) override;
    /// Calls change when the user changed the check box.
    void save() override;

private:
    FileTypeSet types_;
    bool installed_;
    std::function<void(bool)> change_;
    ui::CheckBox* on_{nullptr};
};

}  // namespace dc::app

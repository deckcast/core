// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/file_types_page.hpp>

#include <deckcast/app/form.hpp>

#include <string>
#include <utility>

namespace dc::app {

namespace {

/// Tells if macOS reads the types from the app bundle, so that the user cannot turn them off.
#if defined(__APPLE__)
constexpr bool kFixedBySystem = true;
#else
constexpr bool kFixedBySystem = false;
#endif

/// Gives one line for each type with a role in the selection: the name and the extensions.
std::string type_lines(const FileTypeSet& set, bool own) {
    std::string out;
    for (const auto& type : set.types) {
        if ((type.role == FileTypeRole::owner) != own) {
            continue;
        }
        out += (out.empty() ? "" : "\n") + type.name + " (";
        for (usize i = 0; i < type.extensions.size(); ++i) {
            out += (i == 0 ? "" : ", ") + type.extensions[i];
        }
        out += ")";
    }
    return out;
}

}  // namespace

/// Keeps the types and the function.
FileTypesPage::FileTypesPage(FileTypeSet types, bool installed, std::function<void(bool)> change)
    : SettingsPage(std::string(title)), types_(std::move(types)), installed_(installed), change_(std::move(change)) {}

/// On macOS there is no check box, because the types belong to the app bundle.
void FileTypesPage::build(Form& form) {
    if (kFixedBySystem) {
        form.add_note("macOS connects these files to " + types_.title +
                      ". To use another program for a type, select a file in the Finder and choose File > Get Info > "
                      "Open with.");
    } else {
        on_ = &form.add_check("Open these files with " + types_.title, installed_);
        form.add_note("This is for your user only. If you move " + types_.title +
                      " to another folder, turn it on again.");
    }
    if (const auto own = type_lines(types_, true); !own.empty()) {
        form.add_heading("Opened with a double click");
        form.add_note(own);
    }
    if (const auto other = type_lines(types_, false); !other.empty()) {
        form.add_heading("In the \"Open with\" list");
        form.add_note(other);
    }
}

/// An unchanged check box writes nothing.
void FileTypesPage::save() {
    if (on_ != nullptr && on_->checked() != installed_) {
        installed_ = on_->checked();
        change_(installed_);
    }
}

}  // namespace dc::app

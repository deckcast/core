// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts that more than one page or dialog of a station uses: the buttons for the date, the fields for an item, and
/// the dialog that finds an item of the library.

#include <deckcast/app/form.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast_ui/channel_clock.hpp>
#include <deckcast/broadcast_ui/state_table.hpp>
#include <deckcast/broadcast_ui/station_link.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// The buttons "previous", "today" and "next" with a date.
class DateSteps final : public ui::Stack {
public:
    /// Makes the buttons. noun is for screen readers, for example "day".
    explicit DateSteps(const std::string& noun);

    /// Sets the function that gets -1, 0 (today) or 1.
    void on_step(std::function<void(int)> fn) { on_step_ = std::move(fn); }
    /// Sets the text of the date.
    void set_text(std::string text) { text_->set_text(std::move(text)); }
    /// Gives the text of the date.
    [[nodiscard]] const std::string& text() const noexcept { return text_->text(); }

private:
    std::function<void(int)> on_step_;
    ui::Label* text_;
};

/// The fields for the start of an item: soft, or hard at a time.
class StartFields {
public:
    /// Adds the fields to a form. at is the text of the time of a hard start.
    StartFields(app::Form& form, broadcast::StartMode mode, std::string at, std::string hint);

    /// Gives the start mode.
    [[nodiscard]] broadcast::StartMode mode() const noexcept;
    /// Gives the text of the time.
    [[nodiscard]] const std::string& at() const noexcept { return at_->text(); }

private:
    ui::Dropdown* mode_;
    ui::TextField* at_;
};

/// The fields for an item that does not come from the library: a live source or a graphic.
class LiveFields {
public:
    /// Adds the fields to a form.
    LiveFields(app::Form& form, broadcast::ItemKind kind, std::string title, std::string source);

    /// Gives the kind: live or graphic.
    [[nodiscard]] broadcast::ItemKind kind() const noexcept;
    /// Gives the title.
    [[nodiscard]] const std::string& title() const noexcept { return title_->text(); }
    /// Gives the name of the source or of the template.
    [[nodiscard]] const std::string& source() const noexcept { return source_->text(); }
    /// Gives a text for the person when the fields are not complete, or an empty text.
    [[nodiscard]] std::string problem() const;

private:
    ui::Dropdown* kind_;
    ui::TextField* title_;
    ui::TextField* source_;
};

/// A dialog that finds an item of the library by a part of its title, its artist or its category.
class ItemPicker final : public app::SaveDialog {
public:
    /// Gets the item that the person selected.
    using OnPick = std::function<void(const broadcast::MediaItem&)>;

    /// Makes the dialog. The library stays until the dialog closes.
    ItemPicker(ui::Root& root, std::string title, std::string save_label, Library library, ChannelClock clock,
               OnPick pick);

    /// Shows the items that contain all the words of a text. It shows at most 200 items.
    void search(std::string_view words);

protected:
    /// Gives the selected item to the function.
    std::string save() override;

private:
    Library library_;
    ChannelClock clock_;
    OnPick pick_;
    std::vector<usize> found_;  ///< The index in the library of each row.
    StateTable* table_;
    ui::Label* count_;
};

/// The largest number of items that ItemPicker shows.
inline constexpr usize max_found = 200;

/// Finds the first items of a library that contain all the words, without the case of ASCII letters.
[[nodiscard]] std::vector<usize> find_items(const std::vector<broadcast::MediaItem>& library, std::string_view words,
                                            usize most);

}  // namespace dc::broadcast_ui

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Fields for the settings of filler music and guest mode. Each change saves at once. Internal to dc_venue_ui.

#include <deckcast/app/form.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/venue/song_source.hpp>

#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace dc::venue_ui::detail {

/// One minute in milliseconds.
inline constexpr s64 minute_ms = 60'000;

/// Adds fields that write to variables, then call a function. The variables must live longer than the form.
class SettingFields {
public:
    /// One option of a list: a value and its text.
    template <class T>
    using Option = std::pair<T, std::string>;

    /// Takes the form and the function to call after each change.
    SettingFields(app::Form& form, std::function<void()> changed) : form_(form), changed_(std::move(changed)) {}

    /// Adds a check box for a variable.
    void check(std::string text, bool& value) {
        form_.add_check(std::move(text), value).on_change([&value, changed = changed_](bool checked) {
            value = checked;
            changed();
        });
    }

    /// Adds a list of values for a variable. A present value that is not in the list is added with the text that
    /// describe gives, so that the page does not hide or change it.
    template <class T>
    void choice(std::string label, T& value, std::initializer_list<Option<T>> options,
                const std::function<std::string(T)>& describe) {
        std::vector<T> values;
        std::vector<std::string> texts;
        for (const auto& [v, text] : options) {
            values.push_back(v);
            texts.push_back(text);
        }
        usize selected = 0;
        while (selected < values.size() && values[selected] != value) {
            ++selected;
        }
        if (selected == values.size()) {
            values.push_back(value);
            texts.push_back(describe(value));
        }
        form_.add_choice(std::move(label), std::move(texts), selected)
            .on_change([&value, values = std::move(values), changed = changed_](usize index) {
                value = values[index];
                changed();
            });
    }

    /// Adds the fields that filler music and guest mode share.
    void limits(venue::SongLimits& limits);

private:
    app::Form& form_;
    std::function<void()> changed_;
};

/// Gives a song as one text, for example "Dancing Queen · ABBA".
[[nodiscard]] std::string song_text(const venue::PoolSong& song);

}  // namespace dc::venue_ui::detail

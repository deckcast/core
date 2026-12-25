// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The repeat rules that people select in a calendar, for example "Each week".

#include <deckcast/app/form.hpp>
#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::app {

/// A repeat rule that a person can select by its name.
enum class Repeat : u8 {
    once,             ///< One event.
    daily,            ///< Each day.
    workdays,         ///< Monday to Friday.
    weekends,         ///< Saturday and Sunday.
    weekly,           ///< Each week, on the weekday of the first event.
    every_2_weeks,    ///< Every second week, on the weekday of the first event.
    monthly_weekday,  ///< Each month on the same weekday, for example the second Tuesday.
};

/// Gives the name of a repeat rule, for example "Each week".
[[nodiscard]] const char* name_of(Repeat repeat) noexcept;

/// Gives the RRULE of a repeat rule for a first event on a local day, in days since 1970. Repeat::once gives an empty
/// text.
[[nodiscard]] std::string rule_text(Repeat repeat, s64 day);

/// Gives the name of an RRULE for people. A rule that has no name gives "Special rule" and the RRULE.
[[nodiscard]] std::string repeat_name(std::string_view rule, s64 day);

/// The field of a form that selects a repeat rule. A rule that is not in the list stays as one more option, so that a
/// person who changes a different field does not lose it.
class RepeatField {
public:
    /// Adds the field "Repeat" to a form. rule is the present RRULE of an event on a local day.
    RepeatField(Form& form, std::vector<Repeat> options, std::string_view rule, s64 day);

    /// Gives the RRULE of the selected option for an event on a local day.
    [[nodiscard]] std::string rule(s64 day) const;

private:
    std::vector<Repeat> options_;
    std::string special_;  ///< The rule that is not in the list, or an empty text.
    ui::Dropdown* field_;
};

}  // namespace dc::app

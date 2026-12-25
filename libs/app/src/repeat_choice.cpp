// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/app/repeat_choice.hpp>

#include <deckcast/base/repeat_rule.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::app {

namespace {

/// The name and the RRULE of a repeat rule.
struct RepeatInfo {
    const char* name;
    std::string_view rule;  ///< Empty when the rule needs the day.
};

/// The rules in the order of Repeat.
constexpr std::array<RepeatInfo, 7> repeats = {{
    {"One time", ""},
    {"Each day", "FREQ=DAILY"},
    {"Monday to Friday", "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR"},
    {"Saturday and Sunday", "FREQ=WEEKLY;BYDAY=SA,SU"},
    {"Each week", "FREQ=WEEKLY"},
    {"Every second week", "FREQ=WEEKLY;INTERVAL=2"},
    {"Each month, on the same weekday", ""},
}};

/// Gives the text of a rule that is not in the list.
std::string special_name(std::string_view rule) {
    return "Special rule: " + std::string(rule);
}

}  // namespace

/// Uses the value as the index.
const char* name_of(Repeat repeat) noexcept {
    return repeats[static_cast<usize>(repeat) % repeats.size()].name;
}

/// Only the monthly rule needs the day.
std::string rule_text(Repeat repeat, s64 day) {
    return repeat == Repeat::monthly_weekday ? to_text(monthly_weekday_rule(day))
                                             : std::string(repeats[static_cast<usize>(repeat) % repeats.size()].rule);
}

/// Compares the rule with each rule of the list.
std::string repeat_name(std::string_view rule, s64 day) {
    for (usize i = 0; i < repeats.size(); ++i) {
        if (rule_text(static_cast<Repeat>(i), day) == rule) {
            return repeats[i].name;
        }
    }
    return special_name(rule);
}

/// Adds the present rule at the end when no option gives it.
RepeatField::RepeatField(Form& form, std::vector<Repeat> options, std::string_view rule, s64 day)
    : options_(std::move(options)) {
    std::vector<std::string> names;
    for (const Repeat repeat : options_) {
        names.emplace_back(name_of(repeat));
    }
    const auto same = std::ranges::find_if(options_, [&](Repeat repeat) { return rule_text(repeat, day) == rule; });
    const auto selected = static_cast<usize>(same - options_.begin());
    if (same == options_.end()) {
        special_ = rule;
        names.push_back(special_name(rule));
    }
    field_ = &form.add_choice("Repeat", std::move(names), selected);
}

/// The option after the last one is the special rule.
std::string RepeatField::rule(s64 day) const {
    const usize selected = field_->selected();
    return selected < options_.size() ? rule_text(options_[selected], day) : special_;
}

}  // namespace dc::app

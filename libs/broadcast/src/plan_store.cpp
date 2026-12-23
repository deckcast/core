// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/plan_store.hpp>

#include <deckcast/base/repeat_rule.hpp>
#include <deckcast/base/time_zone.hpp>

#include <string>
#include <string_view>

namespace dc::broadcast {

namespace {

/// The longest texts, in bytes. The columns of the database hold the same number of characters.
constexpr usize max_text = 200;
constexpr usize max_description = 2000;
constexpr usize max_rule = 500;

/// One text of a row, with its name for the message.
struct TextRule {
    std::string_view name;
    const std::string& text;
    usize most;
    bool required{false};
};

/// Checks the length of the texts.
template <usize N>
Result<void> check_texts(const TextRule (&rules)[N]) {
    for (const TextRule& rule : rules) {
        if (rule.required && rule.text.empty()) {
            return fail(ErrorCode::invalid_argument, "The " + std::string(rule.name) + " must not be empty.");
        }
        if (rule.text.size() > rule.most) {
            return fail(ErrorCode::invalid_argument,
                        "The " + std::string(rule.name) + " is longer than " + std::to_string(rule.most) + " bytes.");
        }
    }
    return {};
}

/// Checks a length of a show.
Result<void> check_length(s64 length_s) {
    if (length_s < 1 || length_s > max_show_s) {
        return fail(ErrorCode::invalid_argument, "The length of a show must be from 1 second to 7 days.");
    }
    return {};
}

/// Checks a channel.
Result<void> check(const Channel& c) {
    if (auto ok = check_texts({{"name of the channel", c.name, max_text, true}}); !ok) {
        return ok;
    }
    if (c.time_zone.size() > max_text) {
        return fail(ErrorCode::invalid_argument, "The name of the time zone is too long.");
    }
    if (auto zone = TimeZone::find(c.time_zone); !zone) {
        return fail(ErrorCode::invalid_argument, zone.error().message);
    }
    return {};
}

/// Checks a show.
Result<void> check(const Show& s) {
    return check_texts({{"title of the show", s.title, max_text, true},
                        {"host of the show", s.host, max_text},
                        {"description of the show", s.description, max_description}});
}

/// Checks a show time.
Result<void> check(const ShowTime& t) {
    if (auto ok = check_texts({{"repeat rule", t.rule, max_rule}}); !ok) {
        return ok;
    }
    if (!t.rule.empty()) {
        if (auto rule = parse_repeat_rule(t.rule); !rule) {
            return rule.error();
        }
    }
    return check_length(t.length_s);
}

/// Checks a show change. A cancelled event has no new time.
Result<void> check(const ShowChange& c) {
    if (auto ok = check_texts({{"title of the change", c.title, max_text}, {"host of the change", c.host, max_text}});
        !ok) {
        return ok;
    }
    return c.kind == ShowChangeKind::changed ? check_length(c.length_s) : Result<void>{};
}

}  // namespace

/// Has no state.
PlanStore::~PlanStore() = default;

/// Reads the plan, then finds the events.
Result<std::vector<ShowInstance>> PlanStore::instances(ChannelId channel, s64 from_ms, s64 to_ms) {
    auto read = plan(channel);
    if (!read) {
        return read.error();
    }
    return read.value().instances(from_ms, to_ms);
}

/// Checks, then writes.
Result<ChannelId> PlanStore::save(const Channel& channel) {
    const auto ok = check(channel);
    return ok ? write(channel) : ok.error();
}

/// Checks, then writes.
Result<ShowId> PlanStore::save(const Show& show) {
    const auto ok = check(show);
    return ok ? write(show) : ok.error();
}

/// Checks, then writes.
Result<ShowTimeId> PlanStore::save(const ShowTime& time) {
    const auto ok = check(time);
    return ok ? write(time) : ok.error();
}

/// Checks, then writes.
Result<ShowChangeId> PlanStore::save(const ShowChange& change) {
    const auto ok = check(change);
    return ok ? write(change) : ok.error();
}

}  // namespace dc::broadcast

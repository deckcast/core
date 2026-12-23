// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/plan_store.hpp>

#include <deckcast/base/repeat_rule.hpp>
#include <deckcast/base/time_zone.hpp>

#include <algorithm>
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

/// Checks one slot of a clockwheel.
Result<void> check(const ClockSlot& s) {
    constexpr s64 hour_ms = 3'600'000;
    if (auto ok = check_texts(
            {{"category of the slot", s.category, max_text, s.kind == SlotKind::category || s.kind == SlotKind::fill},
             {"source of the slot", s.source, max_text},
             {"title of the slot", s.title, max_text}});
        !ok) {
        return ok;
    }
    if (s.kind == SlotKind::source && info_of(s.item).recorded) {
        return fail(ErrorCode::invalid_argument, "A source slot must be a live source or a graphic.");
    }
    if (s.offset_ms < 0 || s.offset_ms >= hour_ms) {
        return fail(ErrorCode::invalid_argument, "The time of a slot must be in the hour.");
    }
    if (s.length_ms < (s.secondary() ? 0 : 1) || s.length_ms > hour_ms) {
        return fail(ErrorCode::invalid_argument, "The length of a slot must be from 1 millisecond to 1 hour.");
    }
    return {};
}

/// Checks a clockwheel. The hard slots must be in the order of their times.
Result<void> check(const Clockwheel& w) {
    if (auto ok = check_texts({{"name of the clockwheel", w.name, max_text, true}}); !ok) {
        return ok;
    }
    s64 last_ms = -1;
    for (const ClockSlot& slot : w.slots) {
        if (auto ok = check(slot); !ok) {
            return ok;
        }
        if (slot.start == StartMode::hard && !slot.secondary()) {
            if (slot.offset_ms <= last_ms) {
                return fail(ErrorCode::invalid_argument, "The hard starts of a clockwheel must be in their order.");
            }
            last_ms = slot.offset_ms;
        }
    }
    return {};
}

/// Checks the settings of a channel.
Result<void> check(const ChannelRules& r) {
    if (!r.rate.valid()) {
        return fail(ErrorCode::invalid_argument, "The frame rate must be from 1 to 1000 in one second.");
    }
    const SeparationRules& s = r.separation;
    if (std::min({s.artist_ms, s.title_ms, s.album_ms, s.track_ms}) < 0) {
        return fail(ErrorCode::invalid_argument, "A separation time must not be negative.");
    }
    for (const CategoryWeight& weight : r.weights) {
        if (auto ok = check_texts({{"category", weight.category, max_text, true}}); !ok) {
            return ok;
        }
    }
    return {};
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

/// Checks, then writes.
Result<ClockwheelId> PlanStore::save(const Clockwheel& wheel) {
    const auto ok = check(wheel);
    return ok ? write(wheel) : ok.error();
}

/// Checks, then writes.
Result<ChannelId> PlanStore::save(const ChannelRules& rules) {
    const auto ok = check(rules);
    return ok ? write(rules) : ok.error();
}

}  // namespace dc::broadcast

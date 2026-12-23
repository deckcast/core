// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/schedule.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/repeat_rule.hpp>
#include <deckcast/base/time_zone.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace dc::broadcast {

namespace {

/// Finds the starts of the events of one show time.
class Series {
public:
    /// Reads the rule of the show time. The zone must exist as long as the series.
    [[nodiscard]] static Result<Series> make(const ShowTime& time, const TimeZone& zone) {
        std::optional<RepeatRule> rule;
        if (!time.rule.empty()) {
            auto parsed = parse_repeat_rule(time.rule);
            if (!parsed) {
                return parsed.error();
            }
            rule = std::move(parsed).value();
        }
        return Series(time.starts_local_s, std::move(rule), zone);
    }

    /// Gives the local starts in [from_s, to_s), in order.
    [[nodiscard]] std::vector<s64> starts(s64 from_s, s64 to_s) const {
        if (rule_) {
            return repeat_times(*rule_, first_s_, *zone_, from_s, to_s);
        }
        return first_s_ >= from_s && first_s_ < to_s ? std::vector<s64>{first_s_} : std::vector<s64>{};
    }

    /// Tells if an event starts at a local time.
    [[nodiscard]] bool has(s64 local_s) const { return !starts(local_s, local_s + 1).empty(); }

private:
    /// Keeps the parts.
    Series(s64 first_s, std::optional<RepeatRule> rule, const TimeZone& zone)
        : first_s_(first_s), rule_(std::move(rule)), zone_(&zone) {}

    s64 first_s_;
    std::optional<RepeatRule> rule_;
    const TimeZone* zone_;
};

/// Groups the changes by their show time, and in a show time by the start of the event.
std::unordered_map<ShowTimeId, std::map<s64, const ShowChange*>> changes_by_time(const std::vector<ShowChange>& all) {
    std::unordered_map<ShowTimeId, std::map<s64, const ShowChange*>> out;
    for (const ShowChange& change : all) {
        out[change.show_time].emplace(change.original_local_s, &change);
    }
    return out;
}

/// Gives the text of a change, or the text of the show when the change has none.
const std::string& text_or(const std::string& text, const std::string& fallback) {
    return text.empty() ? fallback : text;
}

/// Orders the events by their start, then in a fixed order.
bool starts_before(const ShowInstance& a, const ShowInstance& b) {
    return std::tie(a.starts_ms, a.show_time, a.original_local_s) <
           std::tie(b.starts_ms, b.show_time, b.original_local_s);
}

}  // namespace

/// Looks for local starts in a window that is one day larger at each end, because the offset of the zone changes. Then
/// it compares the UTC times.
Result<std::vector<ShowInstance>> ChannelPlan::instances(s64 from_ms, s64 to_ms) const {
    auto zone = TimeZone::find(channel.time_zone);
    if (!zone) {
        return zone.error();
    }
    constexpr s64 day_s = 86'400;
    const s64 from_local = zone.value().to_local_s(civil::floor_div(from_ms, 1000)) - day_s;
    const s64 to_local = zone.value().to_local_s(civil::floor_div(to_ms, 1000)) + day_s;

    std::unordered_map<ShowId, const Show*> show_of;
    for (const Show& show : shows) {
        show_of.emplace(show.id, &show);
    }
    const auto change_of = changes_by_time(changes);
    const std::map<s64, const ShowChange*> no_changes;

    std::vector<ShowInstance> out;
    for (const ShowTime& time : times) {
        const auto show = show_of.find(time.show);
        if (show == show_of.end()) {
            continue;
        }
        const auto series = Series::make(time, zone.value());
        if (!series) {
            return series.error();
        }
        /// Adds an event when it has a part in the window.
        const auto add = [&](s64 original, s64 start, s64 length, const ShowChange* change) {
            const s64 starts = zone.value().to_utc_s(start) * 1000;
            const s64 ends = zone.value().to_utc_s(start + length) * 1000;
            if (ends <= starts || ends <= from_ms || starts >= to_ms) {
                return;
            }
            const Show& s = *show->second;
            out.push_back({s.id, time.id, change != nullptr ? change->id : 0, original, starts, ends, time.priority,
                           change != nullptr ? text_or(change->title, s.title) : s.title,
                           change != nullptr ? text_or(change->host, s.host) : s.host});
        };
        const auto changed = change_of.find(time.id);
        const auto& series_changes = changed != change_of.end() ? changed->second : no_changes;
        for (const s64 start : series.value().starts(from_local - time.length_s, to_local)) {
            if (!series_changes.contains(start)) {
                add(start, start, time.length_s, nullptr);
            }
        }
        // The new time can be in the window when the old time is not, so all the changes of the series are read.
        for (const auto& [original, change] : series_changes) {
            if (change->kind == ShowChangeKind::changed && change->starts_local_s < to_local &&
                change->starts_local_s + change->length_s > from_local && series.value().has(original)) {
                add(original, change->starts_local_s, change->length_s, change);
            }
        }
    }
    std::sort(out.begin(), out.end(), starts_before);
    return out;
}

/// Looks for the event of each change.
Result<std::vector<ShowChange>> ChannelPlan::lost_changes() const {
    auto zone = TimeZone::find(channel.time_zone);
    if (!zone) {
        return zone.error();
    }
    const auto change_of = changes_by_time(changes);
    std::vector<ShowChange> lost;
    for (const ShowTime& time : times) {
        const auto found = change_of.find(time.id);
        if (found == change_of.end()) {
            continue;
        }
        const auto series = Series::make(time, zone.value());
        if (!series) {
            return series.error();
        }
        for (const auto& [original, change] : found->second) {
            if (!series.value().has(original)) {
                lost.push_back(*change);
            }
        }
    }
    return lost;
}

/// Compares the events that contain the time.
const ShowInstance* on_air(std::span<const ShowInstance> instances, s64 now_ms) noexcept {
    const ShowInstance* best = nullptr;
    for (const ShowInstance& i : instances) {
        if (i.starts_ms <= now_ms && now_ms < i.ends_ms &&
            (best == nullptr || std::tie(i.priority, i.starts_ms, i.show_time) >
                                    std::tie(best->priority, best->starts_ms, best->show_time))) {
            best = &i;
        }
    }
    return best;
}

/// Goes through the events one time. For each priority, it keeps the event with the latest end.
std::vector<ScheduleProblem> find_problems(std::span<const ShowInstance> instances, s64 from_ms, s64 to_ms) {
    std::vector<ScheduleProblem> out;
    std::map<int, const ShowInstance*> latest;
    s64 covered = from_ms;
    for (const ShowInstance& i : instances) {
        if (i.ends_ms <= from_ms || i.starts_ms >= to_ms) {
            continue;
        }
        if (i.starts_ms > covered) {
            out.push_back({ProblemKind::gap, covered, i.starts_ms, 0, 0});
        }
        covered = std::max(covered, i.ends_ms);
        const ShowInstance*& before = latest[i.priority];
        if (before != nullptr && before->ends_ms > i.starts_ms) {
            const s64 from = std::max(i.starts_ms, from_ms);
            const s64 to = std::min({i.ends_ms, before->ends_ms, to_ms});
            if (from < to) {
                out.push_back({ProblemKind::overlap, from, to, before->show_time, i.show_time});
            }
        }
        if (before == nullptr || i.ends_ms > before->ends_ms) {
            before = &i;
        }
    }
    if (covered < to_ms) {
        out.push_back({ProblemKind::gap, covered, to_ms, 0, 0});
    }
    return out;
}

}  // namespace dc::broadcast

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/campaign.hpp>

#include <deckcast/base/civil.hpp>

#include <algorithm>
#include <numeric>
#include <tuple>
#include <utility>

namespace dc::broadcast {

namespace {

constexpr s64 day_s = 86'400;

/// Two adverts are one after the other when there is less time than this between them, for example one frame.
constexpr s64 same_break_ms = 1000;

/// Gives the local day and the second in the day.
std::pair<s64, s64> local_time(const TimeZone& zone, s64 utc_ms) {
    return civil::split_seconds(zone.to_local_s(civil::floor_div(utc_ms, 1000)));
}

}  // namespace

/// Checks the dates and the day of the week.
bool Campaign::runs_on(s64 day) const noexcept {
    return day >= from_day && day < to_day && ((weekdays >> civil::civil_of_day(day).weekday) & 1U) != 0;
}

/// A person can start an advert by hand on a day without plays, so only the dates are important.
bool Campaign::owns(MediaId media, s64 day) const noexcept {
    return day >= from_day && day < to_day && std::find(adverts.begin(), adverts.end(), media) != adverts.end();
}

/// Gives the message of the first bad value.
Result<void> check(const Campaign& c) {
    const char* problem = nullptr;
    if (c.name.empty()) {
        problem = "A campaign needs a name.";
    } else if (c.to_day <= c.from_day || c.to_day - c.from_day > max_campaign_days) {
        problem = "The last day of a campaign must not be before its first day, or more than 3 years after it.";
    } else if ((c.weekdays & 0x7FU) == 0) {
        problem = "A campaign needs one day of the week or more.";
    } else if (c.from_s < 0 || c.to_s <= c.from_s || c.to_s > day_s) {
        problem = "The hours of a campaign must start before they end, on the same day.";
    } else if (c.target_plays < 0 || c.max_per_day < 0 || c.min_gap_ms < 0) {
        problem = "The numbers of a campaign must not be negative.";
    } else if (c.target_plays == 0 && c.max_per_day == 0) {
        problem = "A campaign needs a target or a number of plays in each day.";
    } else if (c.adverts.empty()) {
        problem = "A campaign needs one advert or more.";
    }
    return problem == nullptr ? Result<void>() : fail(ErrorCode::invalid_argument, problem);
}

/// Uses the local time.
s64 local_day(const TimeZone& zone, s64 utc_ms) {
    return local_time(zone, utc_ms).first;
}

/// Leaves out the campaigns that are not valid and the adverts that the library does not have.
CampaignPlanner::CampaignPlanner(std::vector<Campaign> campaigns, std::span<const MediaItem> library, TimeZone zone)
    : zone_(std::move(zone)) {
    std::unordered_map<MediaId, s64> lengths;
    for (const MediaItem& item : library) {
        if (item.length_ms > 0) {
            lengths.emplace(item.id, item.length_ms);
        }
    }
    for (Campaign& campaign : campaigns) {
        if (!check(campaign)) {
            continue;
        }
        Entry entry;
        for (const MediaId media : campaign.adverts) {
            if (const auto found = lengths.find(media); found != lengths.end()) {
                entry.adverts.push_back({media, found->second});
            }
        }
        entry.plays_of_day.resize(static_cast<usize>(campaign.to_day - campaign.from_day));
        entry.campaign = std::move(campaign);
        entries_.push_back(std::move(entry));
    }
}

/// The first campaign that owns the item gets the play.
void CampaignPlanner::record(MediaId media, s64 at_ms) {
    const s64 day = local_day(zone_, at_ms);
    for (Entry& entry : entries_) {
        const auto advert = std::find_if(entry.adverts.begin(), entry.adverts.end(),
                                         [media](const Advert& a) { return a.media == media; });
        if (advert != entry.adverts.end() && entry.campaign.owns(media, day)) {
            count(entry, *advert, day, at_ms);
            return;
        }
    }
}

/// The largest priority wins, then the largest need, then the first campaign.
std::optional<MediaId> CampaignPlanner::pick(s64 at_ms, s64 free_ms) {
    const auto [day, second_of_day] = local_time(zone_, at_ms);
    const bool same_break = at_ms >= last_start_ms_ && at_ms < last_end_ms_ + same_break_ms;
    Entry* best = nullptr;
    Advert* best_advert = nullptr;
    f64 best_need = 0;
    for (Entry& entry : entries_) {
        const Campaign& c = entry.campaign;
        if (same_break && !c.customer.empty() && c.customer == last_customer_) {
            continue;
        }
        const auto need = need_of(entry, day, second_of_day, at_ms);
        if (!need || (best != nullptr && std::tie(c.priority, *need) <= std::tie(best->campaign.priority, best_need))) {
            continue;
        }
        if (Advert* advert = advert_of(entry, free_ms)) {
            best = &entry;
            best_advert = advert;
            best_need = *need;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    count(*best, *best_advert, day, at_ms);
    return best_advert->media;
}

/// The goal of the day has the plays that earlier days lost.
s64 CampaignPlanner::goal_of(const Entry& entry, s64 day) {
    const Campaign& c = entry.campaign;
    if (c.target_plays == 0) {
        return c.max_per_day;
    }
    const auto today = entry.plays_of_day.begin() + static_cast<ssize>(day - c.from_day);
    const s64 left = c.target_plays - std::accumulate(entry.plays_of_day.begin(), today, s64{0});
    s64 days_left = 0;
    for (s64 d = day; d < c.to_day; ++d) {
        days_left += c.runs_on(d) ? 1 : 0;
    }
    const s64 even = (left + days_left - 1) / days_left;
    return c.max_per_day > 0 ? std::min(c.max_per_day, even) : even;
}

/// The first play is due at the start of the hours, and the next ones at equal times after it.
std::optional<f64> CampaignPlanner::need_of(Entry& entry, s64 day, s64 second, s64 at_ms) {
    const Campaign& c = entry.campaign;
    if (c.paused || second < c.from_s || second >= c.to_s || !c.runs_on(day)) {
        return std::nullopt;
    }
    if (entry.last_ms && std::max(at_ms, *entry.last_ms) - std::min(at_ms, *entry.last_ms) < c.min_gap_ms) {
        return std::nullopt;
    }
    if (entry.goal_day != day) {
        entry.goal = goal_of(entry, day);
        entry.goal_day = day;
    }
    const s64 plays = entry.plays_of_day[static_cast<usize>(day - c.from_day)];
    const f64 passed = static_cast<f64>(second - c.from_s) / static_cast<f64>(c.to_s - c.from_s);
    const f64 due = static_cast<f64>(entry.goal) * passed;
    if (plays >= entry.goal || static_cast<f64>(plays) > due) {
        return std::nullopt;
    }
    return (due - static_cast<f64>(plays) + 1) / static_cast<f64>(entry.goal);
}

/// The first of the adverts with the same number of plays wins.
CampaignPlanner::Advert* CampaignPlanner::advert_of(Entry& entry, s64 free_ms) {
    Advert* best = nullptr;
    for (Advert& advert : entry.adverts) {
        if (advert.length_ms <= free_ms && (best == nullptr || advert.plays < best->plays)) {
            best = &advert;
        }
    }
    return best;
}

/// The caller made sure that the day is a day of the campaign.
void CampaignPlanner::count(Entry& entry, Advert& advert, s64 day, s64 at_ms) {
    ++advert.plays;
    ++entry.plays_of_day[static_cast<usize>(day - entry.campaign.from_day)];
    if (entry.goal_day && day < *entry.goal_day) {
        entry.goal_day.reset();
    }
    entry.last_ms = std::max(at_ms, entry.last_ms.value_or(at_ms));
    if (at_ms >= last_start_ms_) {
        last_customer_ = entry.campaign.customer;
        last_start_ms_ = at_ms;
        last_end_ms_ = at_ms + advert.length_ms;
    }
}

}  // namespace dc::broadcast

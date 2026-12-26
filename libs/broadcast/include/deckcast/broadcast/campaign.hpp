// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The campaigns of the customers of a station: the adverts, the days and the hours, the number of plays, and the
/// choice of the advert for each break. These parts have no database and no clock.

#include <deckcast/base/result.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/spot_picker.hpp>

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace dc::broadcast {

using CampaignId = s64;  ///< The key of a campaign.

/// The longest campaign, in days.
inline constexpr s64 max_campaign_days = 3 * 366;

/// The adverts that a customer bought. The days are local days of the channel, as day numbers (day 0 is 1970-01-01).
struct Campaign {
    CampaignId id{0};              ///< The key. 0 for a new campaign.
    ChannelId channel{0};          ///< The channel. It does not change.
    std::string name;              ///< The name, for example "Spring sale".
    std::string customer;          ///< The customer. Two adverts of one customer do not play one after the other.
    s64 from_day{0};               ///< The first day.
    s64 to_day{0};                 ///< The day after the last day.
    u8 weekdays{0x7F};             ///< The days of the week. Bit 0 is Sunday, and bit 6 is Saturday.
    s64 from_s{0};                 ///< The start of the hours of each day, in seconds after midnight.
    s64 to_s{86'400};              ///< The end of the hours of each day, in seconds after midnight.
    s64 target_plays{0};           ///< The number of plays in all the days. 0 for no target.
    s64 max_per_day{0};            ///< The largest number of plays in one day. 0 for no limit.
    s64 min_gap_ms{0};             ///< The shortest time between the starts of two plays.
    int priority{0};               ///< The campaign with the highest priority gets the time first.
    bool paused{false};            ///< The campaign gets no plays now.
    std::vector<MediaId> adverts;  ///< The adverts in the library. They play in turn.

    /// Tells if the campaign permits plays on a local day.
    [[nodiscard]] bool runs_on(s64 day) const noexcept;

    /// Tells if a play of a library item on a local day is a play of this campaign.
    [[nodiscard]] bool owns(MediaId media, s64 day) const noexcept;

    friend bool operator==(const Campaign&, const Campaign&) = default;
};

/// Checks the values of a campaign. A bad value gives ErrorCode::invalid_argument with a message for a person.
[[nodiscard]] Result<void> check(const Campaign& campaign);

/// Gives the local day number of a time.
[[nodiscard]] s64 local_day(const TimeZone& zone, s64 utc_ms);

/// Selects the adverts of the breaks, so that each campaign gets its plays evenly.
///
/// On each day, a campaign gets the plays that are left, divided by the days that are left. So a day with lost plays
/// makes the next days a little fuller. In a day, the plays are spread over the hours of the campaign. The same
/// campaigns, library and plays always give the same adverts.
class CampaignPlanner final : public SpotPicker {
public:
    /// Takes the campaigns of one channel, the lengths of the adverts from the library, and the zone of the channel.
    CampaignPlanner(std::vector<Campaign> campaigns, std::span<const MediaItem> library, TimeZone zone);

    /// Counts a play. Before the first pick, give the plays of the as-run log from the start of the campaigns, and the
    /// adverts of a rundown that is already planned.
    void record(MediaId media, s64 at_ms);

    /// Gives the advert of the campaign that needs a play the most, or nothing when no campaign is due.
    [[nodiscard]] std::optional<MediaId> pick(s64 at_ms, s64 free_ms) override;

private:
    /// One advert of a campaign.
    struct Advert {
        MediaId media;
        s64 length_ms;
        s64 plays{0};
    };

    /// A campaign with its plays.
    struct Entry {
        Campaign campaign;
        std::vector<Advert> adverts;    ///< The adverts that the library has.
        std::vector<s64> plays_of_day;  ///< The plays of each day from the first day.
        std::optional<s64> last_ms;     ///< The start of the last play.
        std::optional<s64> goal_day;    ///< The day of the goal. The goal is slow to find, so it stays for the day.
        s64 goal{0};                    ///< The number of plays on the day.
    };

    /// Gives how much the campaign needs a play now, or nothing when it must not play. A larger number is more urgent.
    [[nodiscard]] static std::optional<f64> need_of(Entry& entry, s64 day, s64 second, s64 at_ms);

    /// Gives the number of plays that a campaign must get on a day.
    [[nodiscard]] static s64 goal_of(const Entry& entry, s64 day);

    /// Gives the advert with the fewest plays that is not too long, or null.
    [[nodiscard]] static Advert* advert_of(Entry& entry, s64 free_ms);

    /// Counts a play of an advert.
    void count(Entry& entry, Advert& advert, s64 day, s64 at_ms);

    std::vector<Entry> entries_;
    TimeZone zone_;
    std::string last_customer_;  ///< The customer of the last advert.
    s64 last_start_ms_{0};       ///< The start of the last advert.
    s64 last_end_ms_{0};         ///< The end of the last advert.
};

}  // namespace dc::broadcast

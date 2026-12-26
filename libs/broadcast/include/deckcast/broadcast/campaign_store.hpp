// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The campaigns of a channel in a database.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/campaign.hpp>
#include <deckcast/db/change_tracked.hpp>
#include <deckcast/db/connection.hpp>

#include <memory>
#include <string_view>
#include <vector>

namespace dc::broadcast {

/// The campaigns of the channels in one database. For one thread at a time, and not for the audio thread.
///
/// Each write records the entity "campaign" with the key of the campaign.
class CampaignStore final : public db::ChangeTracked {
public:
    /// Opens or makes the tables in a database. The origin names the program in the change log, for example "air".
    [[nodiscard]] static Result<std::unique_ptr<CampaignStore>> open(const db::Config& config,
                                                                     std::string_view origin = {});

    /// Uses a connection that is already open.
    [[nodiscard]] static Result<std::unique_ptr<CampaignStore>> open(std::unique_ptr<db::Connection> connection,
                                                                     std::string_view origin = {});

    /// Adds a campaign when its key is 0, or changes it, and gives its key. The values must obey check().
    [[nodiscard]] Result<CampaignId> save(const Campaign& campaign);

    /// Removes a campaign. The as-run log keeps its plays.
    [[nodiscard]] Result<void> remove(CampaignId campaign);

    /// Gives the campaigns of a channel that have a day in [from_day, to_day), in the order of their first day.
    [[nodiscard]] Result<std::vector<Campaign>> campaigns(ChannelId channel, s64 from_day, s64 to_day);

private:
    /// Takes the open connection and its change log. Use open().
    explicit CampaignStore(Opened opened);
};

}  // namespace dc::broadcast

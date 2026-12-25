// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/campaign_store.hpp>

#include "fit_text.hpp"
#include "open_store.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <unordered_map>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using detail::fit;

constexpr std::string_view campaign_columns =
    "SELECT id, channel_id, campaign_name, customer, from_day, to_day, weekdays, from_s, to_s, target_plays, "
    "max_per_day, min_gap_ms, campaign_priority, paused FROM broadcast_campaign ";
constexpr const char* missing = "The campaign does not exist.";

/// Reads a campaign without its adverts from a row of campaign_columns.
Campaign read_campaign(const db::Statement& s) {
    return {s.column_int(0),
            s.column_int(1),
            s.column_text(2),
            s.column_text(3),
            s.column_int(4),
            s.column_int(5),
            static_cast<u8>(s.column_int(6)),
            s.column_int(7),
            s.column_int(8),
            s.column_int(9),
            s.column_int(10),
            s.column_int(11),
            static_cast<int>(s.column_int(12)),
            s.column_int(13) != 0,
            {}};
}

/// Reads a campaign key and an advert.
std::pair<CampaignId, MediaId> read_advert(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1)};
}

}  // namespace

/// Opens the connection, then the store.
Result<std::unique_ptr<CampaignStore>> CampaignStore::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<CampaignStore>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<CampaignStore>> CampaignStore::open(std::unique_ptr<db::Connection> connection,
                                                           std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<CampaignStore>(new CampaignStore(std::move(opened).value()));
}

/// Keeps the connection and the change log.
CampaignStore::CampaignStore(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Writes the list of the adverts again after each change.
Result<CampaignId> CampaignStore::save(const Campaign& c) {
    if (auto valid = check(c); !valid) {
        return valid.error();
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    CampaignId id = c.id;
    const s64 weekdays = c.weekdays & 0x7F;
    const s64 paused = c.paused ? 1 : 0;
    if (id == 0) {
        // The error of a foreign key is different on each back end.
        const auto channel = db::read_row<s64>(
            *db_, "SELECT id FROM broadcast_channel ", "WHERE id = ?", {c.channel},
            [](const db::Statement& s) { return s.column_int(0); }, "The channel does not exist.");
        if (!channel) {
            return channel.error();
        }
        if (auto ran =
                db_->run("INSERT INTO broadcast_campaign (channel_id, campaign_name, customer, from_day, to_day, "
                         "weekdays, from_s, to_s, target_plays, max_per_day, min_gap_ms, campaign_priority, "
                         "paused) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                         {c.channel, fit(c.name), fit(c.customer), c.from_day, c.to_day, weekdays, c.from_s, c.to_s,
                          c.target_plays, c.max_per_day, c.min_gap_ms, s64{c.priority}, paused});
            !ran) {
            return ran.error();
        }
        id = db_->last_insert_id();
        if (auto logged = changed("campaign", id, ChangeType::insert); !logged) {
            return logged.error();
        }
    } else {
        if (auto ran = logged_one("UPDATE broadcast_campaign SET campaign_name = ?, customer = ?, from_day = ?, "
                                  "to_day = ?, weekdays = ?, from_s = ?, to_s = ?, target_plays = ?, max_per_day = ?, "
                                  "min_gap_ms = ?, campaign_priority = ?, paused = ? WHERE id = ?",
                                  {fit(c.name), fit(c.customer), c.from_day, c.to_day, weekdays, c.from_s, c.to_s,
                                   c.target_plays, c.max_per_day, c.min_gap_ms, s64{c.priority}, paused, id},
                                  missing, "campaign", id, ChangeType::update);
            !ran) {
            return ran.error();
        }
        if (auto ran = db_->run("DELETE FROM broadcast_campaign_advert WHERE campaign_id = ?", {id}); !ran) {
            return ran.error();
        }
    }
    for (const MediaId media : c.adverts) {
        if (auto ran =
                db_->run("INSERT INTO broadcast_campaign_advert (campaign_id, media_id) VALUES (?, ?)", {id, media});
            !ran) {
            return ran.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// The foreign key removes the list of the adverts.
Result<void> CampaignStore::remove(CampaignId campaign) {
    return logged_one("DELETE FROM broadcast_campaign WHERE id = ?", {campaign}, missing, "campaign", campaign,
                      ChangeType::remove);
}

/// Reads the adverts of all the campaigns with one query.
Result<std::vector<Campaign>> CampaignStore::campaigns(ChannelId channel, s64 from_day, s64 to_day) {
    auto out = db::read_rows(*db_, campaign_columns,
                             "WHERE channel_id = ? AND from_day < ? AND to_day > ? ORDER BY from_day, id",
                             {channel, to_day, from_day}, read_campaign);
    if (!out) {
        return out;
    }
    const auto adverts = db::read_rows(
        *db_, "SELECT a.campaign_id, a.media_id FROM broadcast_campaign_advert a ",
        "JOIN broadcast_campaign c ON c.id = a.campaign_id WHERE c.channel_id = ? AND c.from_day < ? AND c.to_day > ? "
        "ORDER BY a.id",
        {channel, to_day, from_day}, read_advert);
    if (!adverts) {
        return adverts.error();
    }
    std::unordered_map<CampaignId, Campaign*> index;
    for (Campaign& campaign : out.value()) {
        index.emplace(campaign.id, &campaign);
    }
    for (const auto& [campaign, media] : adverts.value()) {
        if (const auto found = index.find(campaign); found != index.end()) {
            found->second->adverts.push_back(media);
        }
    }
    return out;
}

}  // namespace dc::broadcast

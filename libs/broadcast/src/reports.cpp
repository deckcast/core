// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/reports.hpp>

#include <deckcast/base/civil.hpp>
#include <deckcast/base/latin_text.hpp>
#include <deckcast/base/text_format.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace dc::broadcast {

namespace {

constexpr std::string_view webcast_categories = "ABCHIJK";

/// Gives the local time with its offset, for example "2026-10-25 02:30:00 +01:00".
std::string time_text(const TimeZone& zone, s64 utc_ms) {
    const s64 utc_s = civil::floor_div(utc_ms, 1000);
    const s64 offset = zone.offset_s(utc_s);
    const auto [day, rest] = civil::split_seconds(utc_s + offset);
    const s64 minutes = (offset < 0 ? -offset : offset) / 60;
    std::array<char, 48> text{};
    std::snprintf(text.data(), text.size(), " %02d:%02d:%02d %c%02d:%02d", static_cast<int>(rest / 3600),
                  static_cast<int>(rest / 60 % 60), static_cast<int>(rest % 60), offset < 0 ? '-' : '+',
                  static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
    return civil::iso_date(day) + text.data();
}

/// Gives a time, or an empty text for 0, which means that there is no time.
std::string optional_time(const TimeZone& zone, s64 utc_ms) {
    return utc_ms == 0 ? std::string() : time_text(zone, utc_ms);
}

/// Gives a number, or an empty text for -1, which means that the number is not known.
std::string optional_number(s64 value) {
    return value < 0 ? std::string() : std::to_string(value);
}

/// Tells if the listeners heard a part of the item.
bool aired(const AsRunEntry& entry) noexcept {
    return entry.state == AsRunState::played || entry.state == AsRunState::cut;
}

/// Gives the time on air. An item that did not play has none.
s64 airtime_of(const AsRunEntry& entry) noexcept {
    return aired(entry) ? std::max<s64>(entry.ends_ms - entry.starts_ms, 0) : 0;
}

/// Starts a report with the channel and its time.
Report start_report(std::string title, const ReportScope& scope, std::vector<ReportColumn> columns) {
    Report report;
    report.title = std::move(title);
    report.facts = {{"Channel", scope.channel},
                    {"From", time_text(scope.zone, scope.from_ms)},
                    {"To", time_text(scope.zone, scope.to_ms)}};
    report.columns = std::move(columns);
    return report;
}

/// Finds the codes of a library item.
class CodeIndex {
public:
    /// Keeps the address of each row.
    explicit CodeIndex(std::span<const RecordingCodes> codes) {
        rows_.reserve(codes.size());
        for (const RecordingCodes& row : codes) {
            rows_.emplace(row.media, &row);
        }
    }

    /// Gives the row, or nullptr.
    [[nodiscard]] const RecordingCodes* find(MediaId media) const {
        const auto found = rows_.find(media);
        return found == rows_.end() ? nullptr : found->second;
    }

private:
    std::unordered_map<MediaId, const RecordingCodes*> rows_;
};

/// Writes the rows of a report of use.
class UseReportText {
public:
    /// Adds a text. The two marks of the format become spaces.
    void add_text(std::string_view text) {
        text::SmallText ascii = text::to_ascii(text);
        for (char& c : ascii.text) {
            if (c == '^' || c == '|' || static_cast<u8>(c) < 32) {
                c = ' ';
            }
        }
        lost_ += ascii.lost;
        add_field("^" + ascii.text + "^");
    }

    /// Adds a number.
    void add_number(s64 value) { add_field(std::to_string(value)); }

    /// Ends the row, and tells if ASCII could show all its characters.
    bool end_row() {
        out_ += "\r\n";
        first_ = true;
        return std::exchange(lost_, 0) == 0;
    }

    /// Gives the text.
    [[nodiscard]] std::string take() && { return std::move(out_); }

private:
    /// Adds a field after the separator.
    void add_field(std::string_view field) {
        if (!first_) {
            out_ += '|';
        }
        out_ += field;
        first_ = false;
    }

    std::string out_;
    usize lost_{0};
    bool first_{true};
};

/// Gives the day of a time without separators, for example "20261225".
std::string compact_day(const TimeZone& zone, s64 utc_ms) {
    std::string day = civil::iso_date(civil::split_seconds(zone.to_local_s(civil::floor_div(utc_ms, 1000))).first);
    std::erase(day, '-');
    return day;
}

}  // namespace

/// The source is in the column of the artist when there is no artist, because a live item has no artist.
Report as_run_report(const ReportScope& scope, std::span<const AsRunEntry> entries) {
    Report report = start_report("As-run log", scope,
                                 {{"Start", 2.2F},
                                  {"Planned", 2.2F},
                                  {"Length", 0.8F, true},
                                  {"Kind", 0.9F},
                                  {"State", 0.8F},
                                  {"Title", 2.6F},
                                  {"Artist or source", 2.2F},
                                  {"Person", 1.2F},
                                  {"Listeners", 0.9F, true}});
    s64 airtime = 0;
    usize on_air = 0;
    report.rows.reserve(entries.size());
    for (const AsRunEntry& e : entries) {
        report.rows.push_back({time_text(scope.zone, e.starts_ms), optional_time(scope.zone, e.planned_ms),
                               format_duration(airtime_of(e)), std::string(info_of(e.kind).name),
                               std::string(name_of(e.state)), e.title, e.artist.empty() ? e.source : e.artist, e.person,
                               optional_number(e.listeners)});
        if (aired(e)) {
            ++on_air;
            // A graphic is on air together with an item that already counts.
            airtime += info_of(e.kind).secondary ? 0 : airtime_of(e);
        }
    }
    report.totals = {{"Items on air", std::to_string(on_air)},
                     {"Items not on air", std::to_string(entries.size() - on_air)},
                     {"Time on air", format_duration(airtime)}};
    return report;
}

/// The totals count a cut advert separately, because a customer does not pay for it in full.
Report proof_of_play_report(const ReportScope& scope, std::span<const AsRunEntry> entries) {
    Report report = start_report("Proof of play", scope,
                                 {{"Advert", 3},
                                  {"Customer", 2},
                                  {"Planned", 2},
                                  {"On air", 2},
                                  {"Length", 0.8F, true},
                                  {"State", 0.9F},
                                  {"Listeners", 0.9F, true}});
    usize complete = 0;
    usize cut = 0;
    s64 airtime = 0;
    for (const AsRunEntry& e : entries) {
        if (e.kind != ItemKind::advert) {
            continue;
        }
        report.rows.push_back({e.title, e.artist, optional_time(scope.zone, e.planned_ms),
                               aired(e) ? time_text(scope.zone, e.starts_ms) : "", format_duration(airtime_of(e)),
                               std::string(name_of(e.state)), optional_number(e.listeners)});
        complete += e.state == AsRunState::played ? 1U : 0U;
        cut += e.state == AsRunState::cut ? 1U : 0U;
        airtime += airtime_of(e);
    }
    report.totals = {{"Adverts played in full", std::to_string(complete)},
                     {"Adverts cut", std::to_string(cut)},
                     {"Adverts not played", std::to_string(report.rows.size() - complete - cut)},
                     {"Time on air", format_duration(airtime)}};
    return report;
}

/// A cut advert is not a play for the target, but the customer sees it. The first campaign that owns an advert gets it,
/// as in the CampaignPlanner.
Report campaign_report(const ReportScope& scope, std::span<const Campaign> campaigns,
                       std::span<const AsRunEntry> entries) {
    Report report = start_report("Campaigns", scope,
                                 {{"Campaign", 2.5F},
                                  {"Customer", 2},
                                  {"First day", 1},
                                  {"Last day", 1},
                                  {"Target", 0.8F, true},
                                  {"Played", 0.8F, true},
                                  {"Cut", 0.6F, true},
                                  {"Left", 0.8F, true},
                                  {"Time on air", 1, true}});
    struct Plays {
        s64 played{0};
        s64 cut{0};
        s64 airtime_ms{0};
    };
    std::vector<Plays> plays(campaigns.size());
    std::unordered_map<MediaId, std::vector<usize>> owners;
    for (usize i = 0; i < campaigns.size(); ++i) {
        for (const MediaId media : campaigns[i].adverts) {
            owners[media].push_back(i);
        }
    }
    for (const AsRunEntry& e : entries) {
        const auto found = owners.find(e.media);
        if (found == owners.end() || !aired(e)) {
            continue;
        }
        const s64 day = local_day(scope.zone, e.starts_ms);
        const auto owner = std::find_if(found->second.begin(), found->second.end(),
                                        [&](usize i) { return campaigns[i].owns(e.media, day); });
        if (owner != found->second.end()) {
            Plays& p = plays[*owner];
            ++(e.state == AsRunState::cut ? p.cut : p.played);
            p.airtime_ms += airtime_of(e);
        }
    }
    s64 played = 0;
    for (usize i = 0; i < campaigns.size(); ++i) {
        const Campaign& c = campaigns[i];
        const bool target = c.target_plays > 0;
        report.rows.push_back({c.name, c.customer, civil::iso_date(c.from_day), civil::iso_date(c.to_day - 1),
                               target ? std::to_string(c.target_plays) : "", std::to_string(plays[i].played),
                               std::to_string(plays[i].cut),
                               target ? std::to_string(std::max<s64>(c.target_plays - plays[i].played, 0)) : "",
                               format_duration(plays[i].airtime_ms)});
        played += plays[i].played;
    }
    report.totals = {{"Campaigns", std::to_string(campaigns.size())}, {"Plays", std::to_string(played)}};
    return report;
}

/// An open alarm has no end and no length.
Report alarm_report(const ReportScope& scope, std::span<const Alarm> alarms) {
    Report report = start_report("Alarms", scope,
                                 {{"Start", 2},
                                  {"End", 2},
                                  {"Length", 0.8F, true},
                                  {"Alarm", 1.1F},
                                  {"Source", 1.5F},
                                  {"Answered", 2},
                                  {"Person", 1.2F},
                                  {"Note", 2.5F}});
    usize no_answer = 0;
    report.rows.reserve(alarms.size());
    for (const Alarm& a : alarms) {
        report.rows.push_back({time_text(scope.zone, a.starts_ms), optional_time(scope.zone, a.ends_ms),
                               a.open() ? "" : format_duration(a.ends_ms - a.starts_ms), std::string(name_of(a.kind)),
                               a.source, optional_time(scope.zone, a.answered_ms), a.person, a.note});
        no_answer += a.answered() ? 0U : 1U;
    }
    report.totals = {{"Alarms", std::to_string(alarms.size())},
                     {"Alarms without an answer", std::to_string(no_answer)}};
    return report;
}

/// An alert that did not go on air has no start and no end.
Report emergency_report(const ReportScope& scope, std::span<const Alert> alerts) {
    Report report = start_report("Emergency alerts", scope,
                                 {{"Received", 2},
                                  {"Level", 0.8F},
                                  {"Event", 1.8F},
                                  {"Area", 2},
                                  {"State", 0.9F},
                                  {"Start", 2},
                                  {"End", 2},
                                  {"Person", 1.2F}});
    usize aired = 0;
    report.rows.reserve(alerts.size());
    for (const Alert& a : alerts) {
        report.rows.push_back({time_text(scope.zone, a.received_ms), std::string(name_of(a.level)), a.event, a.area,
                               std::string(name_of(a.state)), optional_time(scope.zone, a.starts_ms),
                               optional_time(scope.zone, a.ends_ms), a.person});
        aired += a.starts_ms != 0 ? 1U : 0U;
    }
    report.totals = {{"Alerts", std::to_string(alerts.size())}, {"Alerts on air", std::to_string(aired)}};
    return report;
}

/// A key has the texts only when there is no library item, because a person can correct the texts during the month.
std::vector<MusicUse> music_use(std::span<const AsRunEntry> entries, std::span<const RecordingCodes> codes) {
    const CodeIndex index(codes);
    std::unordered_map<std::string, usize> places;
    std::vector<MusicUse> uses;
    std::string key;
    for (const AsRunEntry& e : entries) {
        if (e.kind != ItemKind::song || !aired(e)) {
            continue;
        }
        key = e.media != 0 ? std::to_string(e.media) : '\n' + e.artist + '\n' + e.title + '\n' + e.album;
        const auto [place, added] = places.try_emplace(key, uses.size());
        if (added) {
            const RecordingCodes* code = e.media != 0 ? index.find(e.media) : nullptr;
            uses.push_back({e.artist, e.title, e.album, code != nullptr ? code->isrc : "",
                            code != nullptr ? code->label : "", 0, 0, 0});
        }
        MusicUse& use = uses[place->second];
        ++use.plays;
        use.airtime_ms += airtime_of(e);
        use.performances = use.performances < 0 || e.listeners < 0 ? -1 : use.performances + e.listeners;
    }
    std::sort(uses.begin(), uses.end(), [](const MusicUse& a, const MusicUse& b) {
        return std::tie(a.artist, a.title, a.album, a.isrc) < std::tie(b.artist, b.title, b.album, b.isrc);
    });
    return uses;
}

/// The performances stay empty when they are not known.
Report royalty_report(const ReportScope& scope, std::span<const MusicUse> uses) {
    Report report = start_report("Use of music", scope,
                                 {{"Artist", 2.2F},
                                  {"Title", 2.6F},
                                  {"Album", 2},
                                  {"ISRC", 1.3F},
                                  {"Label", 1.4F},
                                  {"Plays", 0.6F, true},
                                  {"Time on air", 0.9F, true},
                                  {"Performances", 1, true}});
    s64 plays = 0;
    s64 airtime = 0;
    report.rows.reserve(uses.size());
    for (const MusicUse& u : uses) {
        report.rows.push_back({u.artist, u.title, u.album, u.isrc, u.label, std::to_string(u.plays),
                               format_duration(u.airtime_ms), optional_number(u.performances)});
        plays += u.plays;
        airtime += u.airtime_ms;
    }
    report.totals = {{"Recordings", std::to_string(uses.size())},
                     {"Plays", std::to_string(plays)},
                     {"Time on air", format_duration(airtime)}};
    return report;
}

/// The order of the fields is the order of the regulation.
Result<UseReport> soundexchange_report(const WebcastService& service, const ReportScope& scope,
                                       std::span<const MusicUse> uses) {
    std::string file_name;
    for (const char c : text::to_ascii(service.name).text) {
        const bool usable = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        file_name += usable ? std::string(1, c) : "";
    }
    if (file_name.empty()) {
        return fail(ErrorCode::invalid_argument, "The service needs a name with letters or numbers.");
    }
    if (webcast_categories.find(service.category) == std::string_view::npos) {
        return fail(ErrorCode::invalid_argument, "The transmission category must be A, B, C, H, I, J or K.");
    }
    if (scope.to_ms <= scope.from_ms) {
        return fail(ErrorCode::invalid_argument, "The end of the report must be after its start.");
    }
    const auto unknown = std::count_if(uses.begin(), uses.end(), [](const MusicUse& u) { return u.performances < 0; });
    if (unknown > 0) {
        return fail(ErrorCode::invalid_argument,
                    std::to_string(unknown) + " recordings have a play without a number of listeners.");
    }

    UseReport report;
    report.file_name =
        file_name + compact_day(scope.zone, scope.from_ms) + "-" + compact_day(scope.zone, scope.to_ms - 1) + ".txt";
    UseReportText text;
    for (const MusicUse& u : uses) {
        text.add_text(service.name);
        text.add_text(std::string_view(&service.category, 1));
        for (const std::string* field : {&u.artist, &u.title, &u.isrc, &u.album, &u.label}) {
            text.add_text(*field);
        }
        text.add_number(u.performances);
        const bool shown = text.end_row();
        const bool identified = !u.isrc.empty() || (!u.album.empty() && !u.label.empty());
        report.incomplete += shown && identified && !u.artist.empty() && !u.title.empty() ? 0U : 1U;
    }
    report.text = std::move(text).take();
    return report;
}

}  // namespace dc::broadcast

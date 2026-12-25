// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The reports of a station: the as-run log, the proof of play of the adverts, the use of music for the royalties, the
/// alarms and the emergency alerts. Each function gives a dc::Report, and a dc::ReportWriter makes a CSV or a PDF file
/// from it. The report for SoundExchange has its own text format.

#include <deckcast/base/report.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/alarm_log.hpp>
#include <deckcast/broadcast/as_run.hpp>
#include <deckcast/broadcast/campaign.hpp>
#include <deckcast/broadcast/emergency.hpp>

#include <span>
#include <string>
#include <vector>

namespace dc::broadcast {

/// What a report is about. The functions do not filter: read the entries of [from_ms, to_ms) from the log.
struct ReportScope {
    std::string channel;             ///< The name of the channel.
    TimeZone zone{TimeZone::utc()};  ///< The time zone of the times in the report.
    s64 from_ms{0};                  ///< The start of the report, UTC.
    s64 to_ms{0};                    ///< The end of the report, UTC.
};

/// Makes the report of all that the channel played. Each time has its offset from UTC, so that the hour that occurs two
/// times in autumn is clear.
[[nodiscard]] Report as_run_report(const ReportScope& scope, std::span<const AsRunEntry> entries);

/// Makes the report that shows a customer when its adverts played, and which ones did not play.
[[nodiscard]] Report proof_of_play_report(const ReportScope& scope, std::span<const AsRunEntry> entries);

/// Makes the report of the alarms, with the person who answered each one.
[[nodiscard]] Report alarm_report(const ReportScope& scope, std::span<const Alarm> alarms);

/// Makes the report of the emergency alerts, with the times on air and the last person of each one.
[[nodiscard]] Report emergency_report(const ReportScope& scope, std::span<const Alert> alerts);

/// Makes the report of the campaigns: the target, the plays, and the plays that are left at the end of the report.
/// @param scope      The time of the report.
/// @param campaigns  The campaigns of the channel.
/// @param entries    The entries of the log from the first day of the campaigns to the end of the report.
[[nodiscard]] Report campaign_report(const ReportScope& scope, std::span<const Campaign> campaigns,
                                     std::span<const AsRunEntry> entries);

/// The codes of a recording. The as-run log does not have them, so the program reads them from its library.
struct RecordingCodes {
    MediaId media{0};   ///< The library item.
    std::string isrc;   ///< The International Standard Recording Code, for example "USRC17607839".
    std::string label;  ///< The company that sells the recording.
};

/// How frequently a channel played a recording.
struct MusicUse {
    std::string artist;   ///< The artist.
    std::string title;    ///< The title.
    std::string album;    ///< The album.
    std::string isrc;     ///< The ISRC, or empty.
    std::string label;    ///< The label, or empty.
    s64 plays{0};         ///< The number of plays. A play that was cut also counts.
    s64 airtime_ms{0};    ///< The sum of the lengths.
    s64 performances{0};  ///< The plays multiplied by the listeners of each play, or -1 when a play has no number.

    friend bool operator==(const MusicUse&, const MusicUse&) = default;
};

/// Counts the plays of each recording, in the order of the artist and the title. Two entries are the same recording
/// when they have the same library item, or the same texts when they have no library item.
/// @param entries  The entries of the log. Only songs that played are counted.
/// @param codes    The codes of the recordings, or nothing.
[[nodiscard]] std::vector<MusicUse> music_use(std::span<const AsRunEntry> entries,
                                              std::span<const RecordingCodes> codes = {});

/// Makes the report of the use of music, for a royalty society.
[[nodiscard]] Report royalty_report(const ReportScope& scope, std::span<const MusicUse> uses);

/// The service in a report of use for SoundExchange.
struct WebcastService {
    std::string name;  ///< The name of the service, as in its notice of use.
    char category{0};  ///< The transmission category code: A, B, C, H, I, J or K.
};

/// The text file of a report of use.
struct UseReport {
    std::string file_name;  ///< The name of the file, with the first and the last day.
    std::string text;       ///< The text of the file, in ASCII.
    usize incomplete{0};    ///< The rows that need a correction: no artist or title, no ISRC and no album with a label,
                            ///< or a character that ASCII cannot show.
};

/// Makes a report of use for SoundExchange (37 CFR 370.4) without headers. "|" divides the fields, and each text is
/// between two "^".
/// @param service  The service. A name or a category that is not correct gives ErrorCode::invalid_argument.
/// @param scope    The time of the report. Its days are the local days of the time zone.
/// @param uses     The result of music_use(). A recording without its performances gives ErrorCode::invalid_argument,
///                 because the report must have the real number.
[[nodiscard]] Result<UseReport> soundexchange_report(const WebcastService& service, const ReportScope& scope,
                                                     std::span<const MusicUse> uses);

}  // namespace dc::broadcast

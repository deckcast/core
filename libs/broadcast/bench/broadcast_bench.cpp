// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/time_zone.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/alarm_log.hpp>
#include <deckcast/broadcast/campaign.hpp>
#include <deckcast/broadcast/caption.hpp>
#include <deckcast/broadcast/day_log.hpp>
#include <deckcast/broadcast/day_summary.hpp>
#include <deckcast/broadcast/delay.hpp>
#include <deckcast/broadcast/emergency_log.hpp>
#include <deckcast/broadcast/inbox.hpp>
#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/broadcast/recording_index.hpp>
#include <deckcast/broadcast/reports.hpp>
#include <deckcast/broadcast/rotation.hpp>
#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast/rundown_edit.hpp>
#include <deckcast/broadcast/script.hpp>
#include <deckcast/broadcast/splice.hpp>
#include <deckcast/broadcast/trigger.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using dc::s64;
using dc::u64;
using dc::usize;
using namespace dc::broadcast;

constexpr s64 day_s = 86'400;
constexpr s64 week_ms = 7 * day_s * 1000;
constexpr s64 start_s = 1'804'982'400;  // 2027-03-14 00:00, two weeks before the clocks change in Europe.

/// Fills a store with a channel that has a different show in each hour of the week, and changes of the first events of
/// each show. A usual station has 20 to 170 show times.
ChannelId fill(PlanStore& store, s64 show_times, s64 changes_each) {
    const char* zone = dc::has_time_zone_database() ? "Europe/London" : "UTC";
    const ChannelId channel = store.save(Channel{0, ChannelKind::radio, "FM", zone}).value();
    for (s64 i = 0; i < show_times; ++i) {
        const ShowId show = store.save(Show{0, channel, "Show " + std::to_string(i), "Host", "", 0}).value();
        const s64 first = start_s + i % 168 * 3600;
        const ShowTimeId time = store.save(ShowTime{0, show, first, 3600, "FREQ=WEEKLY", 0}).value();
        for (s64 c = 0; c < changes_each; ++c) {
            (void)store.save(ShowChange{0, time, first + c * 7 * day_s, ShowChangeKind::cancelled, 0, 0, "", ""});
        }
    }
    return channel;
}

/// Makes a store in memory with the rows of the arguments.
std::pair<std::unique_ptr<LocalPlanStore>, ChannelId> make_store(benchmark::State& state) {
    auto store = std::move(LocalPlanStore::open(dc::db::Config{}, "bench")).value();
    auto transaction = dc::db::Transaction::begin(store->connection());
    const ChannelId channel = fill(*store, state.range(0), state.range(1));
    (void)transaction.value().commit();
    return {std::move(store), channel};
}

/// Measures the read of a plan from the database, after each change.
void BM_ReadPlan(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    for (auto _ : state) {
        auto plan = store->plan(channel);
        benchmark::DoNotOptimize(plan);
    }
}
BENCHMARK(BM_ReadPlan)->Args({24, 0})->Args({168, 10});

/// Measures the events of the week of a calendar, one year after the start of the series.
void BM_WeekInstances(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    const ChannelPlan plan = store->plan(channel).value();
    const s64 from = start_s * 1000 + 54 * week_ms;
    for (auto _ : state) {
        auto week = plan.instances(from, from + week_ms);
        benchmark::DoNotOptimize(week);
    }
}
BENCHMARK(BM_WeekInstances)->Args({24, 0})->Args({168, 0})->Args({168, 10});

/// Measures the gaps, the overlaps and the show on air of one week, which a screen finds again for each picture.
void BM_WeekRules(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    const s64 from = start_s * 1000 + 54 * week_ms;
    const auto week = store->instances(channel, from, from + week_ms).value();
    for (auto _ : state) {
        benchmark::DoNotOptimize(find_problems(week, from, from + week_ms));
        benchmark::DoNotOptimize(on_air(week, from + week_ms - 1));
    }
}
BENCHMARK(BM_WeekRules)->Args({168, 0});

/// Measures the save of a show time that is already there.
void BM_SaveShowTime(benchmark::State& state) {
    auto [store, channel] = make_store(state);
    PlanStore& plans = *store;
    ShowTime time = plans.plan(channel).value().times.front();
    for (auto _ : state) {
        time.length_s = time.length_s == 3600 ? 1800 : 3600;
        benchmark::DoNotOptimize(plans.save(time));
    }
}
BENCHMARK(BM_SaveShowTime)->Args({168, 0});

/// Makes a library in 8 categories. One artist has about 12 songs.
std::vector<MediaItem> songs(s64 count) {
    std::vector<MediaItem> out;
    out.reserve(static_cast<usize>(count));
    for (s64 i = 0; i < count; ++i) {
        const auto random = static_cast<s64>(mix_random(static_cast<u64>(i)) >> 1U);
        out.push_back({i + 1, ItemKind::song, "Song title " + std::to_string(i),
                       "Artist name " + std::to_string(random % (count / 12 + 1)), "Album " + std::to_string(i / 10),
                       "Category " + std::to_string(i % 8), 150'000 + random % 120'000});
    }
    return out;
}

/// Gives the parts of the items for the rotation.
std::vector<RotationItem> rotation_items(const std::vector<MediaItem>& media) {
    std::vector<RotationItem> out;
    for (const MediaItem& m : media) {
        out.push_back({m.id, m.artist, m.title, m.album, m.category});
    }
    return out;
}

/// Measures one pick and its record with the index of the rotation.
void BM_PickIndex(benchmark::State& state) {
    const auto media = songs(state.range(0));
    const auto items = rotation_items(media);
    Rotation rotation;
    rotation.set_library(items);
    s64 now = 0;
    for (auto _ : state) {
        const auto pick = rotation.pick(now += 200'000);
        rotation.record(items[pick->index], now);
    }
}
BENCHMARK(BM_PickIndex)->Arg(10'000)->Arg(100'000)->Arg(1'000'000);

/// Measures one pick with a search of all the items, to compare it with the index.
void BM_PickScan(benchmark::State& state) {
    const auto media = songs(state.range(0));
    const auto items = rotation_items(media);
    Rotation rules;
    std::unordered_map<MediaId, s64> plays;
    s64 now = 0;
    for (auto _ : state) {
        now += 200'000;
        const RotationItem* best = nullptr;
        s64 best_play = std::numeric_limits<s64>::max();
        for (const RotationItem& item : items) {
            const auto play = plays.find(item.id);
            const s64 last = play != plays.end() ? play->second : -1;
            if (last < best_play && rules.allowed(item, now)) {
                best = &item;
                best_play = last;
            }
        }
        plays[best->id] = now;
        rules.record(*best, now);
    }
}
BENCHMARK(BM_PickScan)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures the index of a library, which a program makes at its start.
void BM_SetLibrary(benchmark::State& state) {
    const auto media = songs(state.range(0));
    const auto items = rotation_items(media);
    for (auto _ : state) {
        Rotation rotation;
        rotation.set_library(items);
        benchmark::DoNotOptimize(rotation);
    }
}
BENCHMARK(BM_SetLibrary)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMillisecond);

/// Makes a plan with a clockwheel of 16 songs, and a show in each hour of the week.
ChannelPlan music_plan() {
    auto store = std::move(LocalPlanStore::open(dc::db::Config{}, "bench")).value();
    ChannelPlan plan = store->plan(fill(*store, 168, 0)).value();
    ClockSlot slot;
    slot.category = "Category 1";
    plan.clockwheels.push_back({1, plan.channel.id, "Music", std::vector<ClockSlot>(16, slot)});
    plan.rules.clockwheel = 1;
    return plan;
}

/// Measures the rundown of 7 days, without the index of the library.
void BM_WeekRundown(benchmark::State& state) {
    RundownMaker maker(music_plan(), songs(state.range(0)));
    s64 from = start_s * 1000;
    for (auto _ : state) {
        const auto week = maker.make(from, from + week_ms);
        state.counters["items"] = static_cast<double>(week.value().items.size());
        from += week_ms;
    }
}
BENCHMARK(BM_WeekRundown)->Arg(10'000)->Arg(100'000)->Unit(benchmark::kMillisecond);

/// Measures the save of the rundown of 24 hours again.
void BM_SaveDayRundown(benchmark::State& state) {
    auto log = std::move(DayLog::open(dc::db::Config{}, "bench")).value();
    (void)log->connection().run("INSERT INTO broadcast_channel (kind, channel_name, time_zone) VALUES (0, 'A', 'UTC')");
    const ChannelId channel = log->connection().last_insert_id();
    RundownMaker maker(music_plan(), songs(10'000));
    const Rundown day = maker.make(start_s * 1000, (start_s + day_s) * 1000).value();
    for (auto _ : state) {
        benchmark::DoNotOptimize(log->save(channel, day));
    }
}
BENCHMARK(BM_SaveDayRundown)->Unit(benchmark::kMicrosecond);

/// Measures one new entry of the as-run log, in a log with the number of entries of the argument.
void BM_AppendAsRun(benchmark::State& state) {
    auto log = std::move(DayLog::open(dc::db::Config{}, "bench")).value();
    AsRunEntry entry;
    entry.title = "Song title";
    entry.artist = "Artist name";
    std::vector<AsRunEntry> old(static_cast<usize>(state.range(0)), entry);
    for (AsRunEntry& e : old) {
        e.starts_ms = entry.starts_ms += 200'000;
    }
    (void)log->append(1, old);
    for (auto _ : state) {
        entry.starts_ms += 200'000;
        benchmark::DoNotOptimize(log->append(1, {&entry, 1}));
    }
}
BENCHMARK(BM_AppendAsRun)->Arg(0)->Arg(150'000);

/// Measures the log of one day, in a log of one year.
void BM_ReadAsRunDay(benchmark::State& state) {
    auto log = std::move(DayLog::open(dc::db::Config{}, "bench")).value();
    std::vector<AsRunEntry> year(150'000);
    for (usize i = 0; i < year.size(); ++i) {
        year[i].title = "Song title";
        year[i].starts_ms = static_cast<s64>(i) * 200'000;
    }
    (void)log->append(1, year);
    for (auto _ : state) {
        benchmark::DoNotOptimize(log->as_run(1, 100 * day_s * 1000, 101 * day_s * 1000));
    }
}
BENCHMARK(BM_ReadAsRunDay)->Unit(benchmark::kMicrosecond);

/// Makes a day of soft songs from a library.
std::vector<RundownItem> make_day(usize library_size) {
    std::vector<RundownItem> items(430);
    for (usize i = 0; i < items.size(); ++i) {
        items[i].media = static_cast<MediaId>(i * library_size / items.size() + 1);
        items[i].title = "Song title";
        items[i].artist = "Artist name";
        items[i].starts_ms = static_cast<s64>(i) * 200'000;
        items[i].ends_ms = items[i].starts_ms + 200'000;
    }
    return items;
}

/// Measures the new times of a day after an edit of its first item, with a library of the size of the argument.
void BM_RetimeDay(benchmark::State& state) {
    std::vector<MediaItem> library(static_cast<usize>(state.range(0)));
    for (usize i = 0; i < library.size(); ++i) {
        library[i].id = static_cast<MediaId>(i + 1);
        library[i].length_ms = 200'000;
    }
    const auto items = make_day(library.size());
    for (auto _ : state) {
        benchmark::DoNotOptimize(retime(items, 0, TickRate{30'000, 1001}, library, {0, 2 * day_s * 1000, false}));
    }
}
BENCHMARK(BM_RetimeDay)->Arg(1000)->Arg(100'000)->Unit(benchmark::kMicrosecond);

/// Measures the summary of the log of one day.
void BM_SummarizeDay(benchmark::State& state) {
    const auto items = make_day(1000);
    std::vector<AsRunEntry> log(items.size());
    for (usize i = 0; i < log.size(); ++i) {
        log[i].planned_ms = items[i].starts_ms;
        log[i].starts_ms = items[i].starts_ms + static_cast<s64>(i % 9) * 1000;
        log[i].ends_ms = log[i].starts_ms + 200'000;
    }
    const dc::TimeZone zone = dc::TimeZone::utc();
    for (auto _ : state) {
        benchmark::DoNotOptimize(summarize(log, items, zone));
    }
}
BENCHMARK(BM_SummarizeDay)->Unit(benchmark::kMicrosecond);

/// Measures one value of a monitor. A program with many sources does it some times in each second.
void BM_AlarmUpdate(benchmark::State& state) {
    AlarmMonitor monitor(AlarmRule::silence(), "Main output");
    s64 now_ms = 0;
    for (auto _ : state) {
        now_ms += 100;
        benchmark::DoNotOptimize(monitor.update(now_ms, -20.0));
    }
}
BENCHMARK(BM_AlarmUpdate);

/// Measures the start and the end of an alarm, in a log with the number of alarms of the argument.
void BM_RecordAlarm(benchmark::State& state) {
    const auto log = AlarmLog::open(dc::db::Config{}).value();
    AlarmChange change{AlarmKind::silence, "Main output", true, 0};
    const auto record = [&](bool raised) {
        change.raised = raised;
        ++change.at_ms;
        return log->record(1, change).ok();
    };
    auto transaction = dc::db::Transaction::begin(log->connection());
    for (s64 i = 0; i < state.range(0); ++i) {
        benchmark::DoNotOptimize(record(true) && record(false));
    }
    (void)transaction.value().commit();
    for (auto _ : state) {
        benchmark::DoNotOptimize(record(true) && record(false));
    }
}
BENCHMARK(BM_RecordAlarm)->Arg(0)->Arg(10'000);

/// Makes the log of one month: 13,000 songs from a library of 2,000 songs.
std::vector<AsRunEntry> make_month() {
    std::vector<AsRunEntry> log(13'000);
    for (usize i = 0; i < log.size(); ++i) {
        const usize song = i * 7 % 2000;
        log[i].media = static_cast<MediaId>(song + 1);
        log[i].title = "Song title " + std::to_string(song);
        log[i].artist = "Artist name " + std::to_string(song % 300);
        log[i].starts_ms = static_cast<s64>(i) * 200'000;
        log[i].ends_ms = log[i].starts_ms + 200'000;
        log[i].listeners = 100;
    }
    return log;
}

/// Measures the as-run report of one month.
void BM_AsRunReport(benchmark::State& state) {
    const auto log = make_month();
    for (auto _ : state) {
        benchmark::DoNotOptimize(as_run_report({}, log));
    }
}
BENCHMARK(BM_AsRunReport)->Unit(benchmark::kMillisecond);

/// Measures the count of the plays in one month.
void BM_MusicUse(benchmark::State& state) {
    const auto log = make_month();
    for (auto _ : state) {
        benchmark::DoNotOptimize(music_use(log));
    }
}
BENCHMARK(BM_MusicUse)->Unit(benchmark::kMillisecond);

/// Measures the adverts of a day: 288 breaks of 2 minutes, with the number of campaigns of the argument.
void BM_PlanAdverts(benchmark::State& state) {
    const s64 day = start_s / day_s;
    std::vector<MediaItem> library;
    std::vector<Campaign> campaigns;
    for (s64 i = 0; i < state.range(0); ++i) {
        library.push_back({i + 1, ItemKind::advert, "Advert", "", "", "", 30'000});
        Campaign c;
        c.name = "Campaign";
        c.customer = "Customer " + std::to_string(i);
        c.from_day = day - i % 60;
        c.to_day = c.from_day + 90;
        c.target_plays = 900;
        c.min_gap_ms = 1'800'000;
        c.adverts = {i + 1};
        campaigns.push_back(std::move(c));
    }
    for (auto _ : state) {
        CampaignPlanner planner(campaigns, library, dc::TimeZone::utc());
        for (s64 b = 0; b < 288; ++b) {
            for (s64 spot = 0; spot < 4; ++spot) {
                benchmark::DoNotOptimize(
                    planner.pick(start_s * 1000 + b * 300'000 + spot * 30'000, 120'000 - spot * 30'000));
            }
        }
    }
}
BENCHMARK(BM_PlanAdverts)->Arg(20)->Arg(200)->Unit(benchmark::kMillisecond);

/// Measures a search in the index of 90 days with a file for each hour.
void BM_FindRecordings(benchmark::State& state) {
    const auto index = RecordingIndex::open(dc::db::Config{}).value();
    auto transaction = dc::db::Transaction::begin(index->connection());
    for (s64 h = 0; h < 90 * 24; ++h) {
        benchmark::DoNotOptimize(index->add({0, 1, "Main", "file.opus", h * 3'600'000, (h + 1) * 3'600'000, 1, ""}));
    }
    (void)transaction.value().commit();
    const s64 at = 89 * 24 * s64{3'600'000};
    for (auto _ : state) {
        benchmark::DoNotOptimize(index->recordings(1, "Main", at, at + 7'200'000));
    }
}
BENCHMARK(BM_FindRecordings)->Unit(benchmark::kMicrosecond);

/// Measures the rules for one message of 500 bytes, with a list of 200 words.
void BM_Moderate(benchmark::State& state) {
    ModerationRules rules;
    for (int i = 0; i < 200; ++i) {
        rules.blocked_words.push_back("word" + std::to_string(i));
    }
    const Moderator moderator(rules);
    Message message;
    while (message.text.size() < 500) {
        message.text += "Please play a nice song for my friend. ";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(moderator.check(message, 0));
    }
}
BENCHMARK(BM_Moderate);

/// Measures a new message in an inbox with 100,000 messages.
void BM_ReceiveMessage(benchmark::State& state) {
    const auto inbox = Inbox::open(dc::db::Config{}).value();
    const Moderator moderator(ModerationRules{});
    Message message;
    message.channel = 1;
    message.text = "Hello";
    const auto receive = [&] {
        ++message.received_ms;
        message.sender = "+1555" + std::to_string(message.received_ms % 5000);
        message.outside_id = std::to_string(message.received_ms);
        return inbox->receive(message, moderator).ok();
    };
    auto transaction = dc::db::Transaction::begin(inbox->connection());
    bool good = inbox->connection()
                    .run("INSERT INTO broadcast_channel (kind, channel_name, time_zone) VALUES (0, 'FM', 'UTC')")
                    .ok();
    for (int i = 0; i < 100'000 && good; ++i) {
        good = receive();
    }
    (void)transaction.value().commit();
    if (!good) {
        state.SkipWithError("The inbox did not take the messages.");
        return;
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(receive());
    }
}
BENCHMARK(BM_ReceiveMessage)->Unit(benchmark::kMicrosecond);

/// Measures the read time of a story of 100,000 bytes. A screen does it after each key.
void BM_ReadTime(benchmark::State& state) {
    std::string text;
    while (text.size() < 100'000) {
        text += "The mayor said in 2027 that the new bridge opens soon. [Clip 0:20] ";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(read_time_ms(text));
    }
}
BENCHMARK(BM_ReadTime)->Unit(benchmark::kMicrosecond);

/// Measures a press of a contact in a station with 500 triggers.
void BM_Trigger(benchmark::State& state) {
    std::vector<Trigger> triggers(500);
    for (usize i = 0; i < triggers.size(); ++i) {
        triggers[i].input = "Input " + std::to_string(i);
    }
    TriggerMap map(triggers);
    bool on = false;
    s64 now_ms = 0;
    for (auto _ : state) {
        on = !on;
        now_ms += 1'000;
        benchmark::DoNotOptimize(map.update(TriggerSource::contact, "Input 250", on, now_ms));
    }
}
BENCHMARK(BM_Trigger);

/// Measures the length of a delay that builds. The player asks for it often.
void BM_DelayDepth(benchmark::State& state) {
    DelayControl delay({8'000, 8'000, 80'000, 80'000, {30'000, 1'001}});
    delay.start(0);
    s64 now_ms = 0;
    for (auto _ : state) {
        now_ms = (now_ms + 7) % 80'000;
        benchmark::DoNotOptimize(delay.depth_ms(now_ms));
    }
}
BENCHMARK(BM_DelayDepth);

/// Measures the captions and the WebVTT file of a text of 100,000 bytes, which is a program of two hours.
void BM_Captions(benchmark::State& state) {
    std::string text;
    while (text.size() < 100'000) {
        text += "The mayor said that the new bridge opens soon. ";
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(to_webvtt(split_captions(text, 0, 7'200'000)));
    }
}
BENCHMARK(BM_Captions)->Unit(benchmark::kMillisecond);

/// Measures the write and the read of an advert marker.
void BM_Splice(benchmark::State& state) {
    const SpliceInsert splice{1, false, true, 900'000, 2'700'000, true, 1, 0, 0};
    for (auto _ : state) {
        benchmark::DoNotOptimize(decode_splice(encode_splice(splice)));
    }
}
BENCHMARK(BM_Splice);

/// Measures the search for the next alert in a log of 10,000 alerts. A program does it after each change.
void BM_NextAlert(benchmark::State& state) {
    const auto log = AlertLog::open(dc::db::Config{}).value();
    auto transaction = dc::db::Transaction::begin(log->connection());
    Alert alert;
    alert.channel = 1;
    alert.event = "Flood";
    bool good = true;
    for (int i = 0; i < 10'000 && good; ++i) {
        alert.received_ms = i;
        alert.expires_ms = i + 1;
        good = log->receive(alert, {}).ok();
    }
    alert.expires_ms = 1'000'000;
    good = good && log->receive(alert, {}).ok() && transaction.value().commit().ok();
    if (!good) {
        state.SkipWithError("The log did not take the alerts.");
        return;
    }
    for (auto _ : state) {
        const auto open = log->open_alerts(1, 500'000);
        benchmark::DoNotOptimize(next_alert(open.value(), 500'000));
    }
}
BENCHMARK(BM_NextAlert)->Unit(benchmark::kMicrosecond);

}  // namespace

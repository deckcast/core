// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue/quiz_source.hpp>
#include <deckcast/venue/quiz_store.hpp>
#include <deckcast/venue/singer_store.hpp>
#include <deckcast/venue/song_source.hpp>

#include "database_file.hpp"
#include "pool_test_util.hpp"
#include "quiz_test_util.hpp"

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using dc::s64;
using namespace dc::venue;

/// The length of a block of the generated nights.
constexpr s64 block_ms = 600'000;

/// Opens a store in memory with one night of n blocks and n moments. The two programs take turns when changes is true.
std::pair<std::unique_ptr<NightStore>, NightId> make_night(s64 n, bool changes = false) {
    auto store = std::move(NightStore::open(dc::db::Config{}, "bench")).value();
    auto transaction = dc::db::Transaction::begin(store->connection());
    const NightId night = store->add_night({0, "Night", "Venue", 0, n * block_ms}).value();
    for (s64 i = 0; i < n; ++i) {
        const char* app = changes && i % 2 != 0 ? "floor" : "vox";
        (void)store->add_block({0, night, BlockKind::karaoke, app, "Block", "Host", i * block_ms, (i + 1) * block_ms});
        (void)store->add_moment({0, night, MomentKind::message, app, "Text", i * block_ms, MomentState::waiting});
    }
    (void)transaction.value().commit();
    return {std::move(store), night};
}

/// Measures plan(), which each program calls after each change. A usual night has 5 to 20 blocks.
void BM_ReadPlan(benchmark::State& state) {
    auto [store, night] = make_night(state.range(0));
    for (auto _ : state) {
        auto plan = store->plan(night);
        benchmark::DoNotOptimize(plan);
    }
}
BENCHMARK(BM_ReadPlan)->Arg(10)->Arg(100);

/// Measures the rules that the screens call for each picture, at the end of the night, where the search is longest.
void BM_CurrentBlock(benchmark::State& state) {
    auto [store, night] = make_night(state.range(0));
    const NightPlan plan = store->plan(night).value();
    const s64 now = plan.night.ends_ms - 1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(plan.current_block(now));
        benchmark::DoNotOptimize(plan.late_ms(now));
    }
}
BENCHMARK(BM_CurrentBlock)->Arg(10)->Arg(100);

/// Measures move_rest() from the start of the night, so that all the rows but the first move.
void BM_MoveRest(benchmark::State& state) {
    auto [store, night] = make_night(state.range(0));
    s64 by = 1000;
    for (auto _ : state) {
        auto moved = store->move_rest(night, 1, by);
        benchmark::DoNotOptimize(moved);
        by = -by;
    }
}
BENCHMARK(BM_MoveRest)->Arg(10)->Arg(100);

/// Measures a request and a cancel of a handover. The rollback removes the row, so that the night does not grow.
void BM_Handover(benchmark::State& state) {
    auto [store, night] = make_night(10, true);
    const NightPlan plan = store->plan(night).value();
    Handover h;
    h.night = night;
    h.from = plan.blocks[0].id;
    h.to = plan.blocks[1].id;
    for (auto _ : state) {
        auto transaction = dc::db::Transaction::begin(store->connection());
        const auto id = store->request_handover(h, 1);
        auto done = store->handover_event(night, id.value(), HandoverEvent::cancel, 2);
        benchmark::DoNotOptimize(done);
        (void)transaction.value().rollback();
    }
}
BENCHMARK(BM_Handover);

/// Opens a store in memory with n series that repeat each week, from nights of ten blocks.
std::unique_ptr<NightStore> make_series(s64 n) {
    auto [store, night] = make_night(10);
    const NightPlan plan = store->plan(night).value();
    for (s64 i = 0; i < n; ++i) {
        const NightId source = i == 0 ? night : store->add_night(plan.night).value();
        (void)store->add_series(source, "+01:00", "FREQ=WEEKLY");
    }
    return std::move(store);
}

/// Measures planned_nights() for eight weeks that start after five years, so that the rules have a long history. A
/// venue has at most about seven series.
void BM_PlannedNights(benchmark::State& state) {
    auto store = make_series(state.range(0));
    constexpr s64 day_ms = 86'400'000;
    for (auto _ : state) {
        auto planned = store->planned_nights(1826 * day_ms, 1882 * day_ms);
        benchmark::DoNotOptimize(planned);
    }
}
BENCHMARK(BM_PlannedNights)->Arg(1)->Arg(7);

/// Measures make_night() for a night of ten blocks and ten moments. The rollback removes the night.
void BM_MakeNight(benchmark::State& state) {
    auto store = make_series(1);
    const SeriesId series = store->series().value().front().id;
    for (auto _ : state) {
        auto transaction = dc::db::Transaction::begin(store->connection());
        auto night = store->make_night(series, 7);
        benchmark::DoNotOptimize(night);
        (void)transaction.value().rollback();
    }
}
BENCHMARK(BM_MakeNight);

/// Makes a list of n singers with three songs each.
SingerList make_singers(s64 n, TurnKind kind) {
    SingerList list;
    list.settings.kind = kind;
    for (s64 i = 1; i <= n; ++i) {
        Singer singer;
        singer.id = i;
        list.singers.push_back(singer);
        for (s64 k = 0; k < 3; ++k) {
            SingerSong song;
            song.id = i * 3 + k;
            song.singer = i;
            song.queued_ms = (i * 7919) % 1000 + k;
            list.songs.push_back(song);
        }
    }
    return list;
}

/// Measures the order of the turns, which each screen calculates after a change. A busy night has about 40 singers.
void BM_Turns(benchmark::State& state) {
    const auto kind = static_cast<TurnKind>(state.range(1));
    const SingerList list = make_singers(state.range(0), kind);
    for (auto _ : state) {
        auto turns = TurnRule::of(kind).turns(list, 1);
        benchmark::DoNotOptimize(turns);
    }
}
BENCHMARK(BM_Turns)->ArgsProduct({{40, 400}, {0, 1, 2}});

/// A night with n singers of three songs each, in a database in memory.
struct SingerNight {
    std::unique_ptr<SingerStore> store;  ///< The store.
    NightId night;                       ///< The night.
};

/// Makes the night. The store of the singers also makes the table of the nights.
SingerNight make_singer_night(s64 n) {
    auto store = std::move(SingerStore::open(dc::db::Config{}, "bench")).value();
    auto& db = store->connection();
    auto transaction = dc::db::Transaction::begin(db);
    (void)db.execute("INSERT INTO venue_night (id, starts_ms, ends_ms) VALUES (1, 0, 1000)");
    for (s64 i = 0; i < n; ++i) {
        Singer singer;
        singer.night = 1;
        singer.name = "Singer";
        SingerSong song;
        song.night = 1;
        song.singer = store->add_singer(singer).value();
        song.title = "Song";
        for (int k = 0; k < 3; ++k) {
            (void)store->add_song(song);
        }
    }
    (void)transaction.value().commit();
    return {std::move(store), 1};
}

/// Measures list(), which each program calls after each change.
void BM_ReadSingers(benchmark::State& state) {
    const SingerNight n = make_singer_night(state.range(0));
    for (auto _ : state) {
        auto list = n.store->list(n.night);
        benchmark::DoNotOptimize(list);
    }
}
BENCHMARK(BM_ReadSingers)->Arg(40)->Arg(400);

/// Measures a change of the turn: the start of a song and its way back into the list.
void BM_StartSong(benchmark::State& state) {
    const SingerNight n = make_singer_night(state.range(0));
    const SongId song = n.store->list(n.night).value().songs.front().id;
    for (auto _ : state) {
        auto started = n.store->start_song(n.night, song, "vox", 1);
        auto back = n.store->put_back(n.night, song);
        benchmark::DoNotOptimize(started);
        benchmark::DoNotOptimize(back);
    }
}
BENCHMARK(BM_StartSong)->Arg(40)->Arg(400);

/// The number of songs that played before the measurement: a long night.
constexpr s64 played_songs = 300;

/// Measures the choice of the next song with the index of the tempo, when all the songs near the tempo already played.
void BM_NextSong(benchmark::State& state) {
    const SongPool pool(test::random_songs(static_cast<dc::usize>(state.range(0))));
    PlayLog log;
    SongSource source(pool, log, {}, 1);
    const MixTarget target{124.0, {8, true}};
    for (s64 i = 0; i < played_songs; ++i) {
        source.started(*source.next(target, i), i);
    }
    for (auto _ : state) {
        auto song = source.next(target, played_songs);
        benchmark::DoNotOptimize(song);
    }
}
BENCHMARK(BM_NextSong)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures the choice in a pool in which no song has a key, where the search for a good key is longest.
void BM_NextSongNoKeys(benchmark::State& state) {
    auto songs = test::random_songs(static_cast<dc::usize>(state.range(0)));
    for (PoolSong& song : songs) {
        song.key = {};
    }
    const SongPool pool(std::move(songs));
    PlayLog log;
    SongSource source(pool, log, {}, 1);
    for (auto _ : state) {
        auto song = source.next({124.0, {8, true}}, 1);
        benchmark::DoNotOptimize(song);
    }
}
BENCHMARK(BM_NextSongNoKeys)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures a read of all the songs for the nearest tempo, to compare it with BM_NextSong.
void BM_NextSongFullScan(benchmark::State& state) {
    const SongPool pool(test::random_songs(static_cast<dc::usize>(state.range(0))));
    PlayLog log;
    const SongSource source(pool, log, {}, 1);
    for (auto _ : state) {
        const PoolSong* best = nullptr;
        dc::f64 best_distance = std::numeric_limits<dc::f64>::max();
        for (const PoolSong& song : pool.songs()) {
            const dc::f64 distance = SongPool::tempo_distance(song.bpm, 124.0);
            if (distance < best_distance && source.refusal(song, 1) == SongSource::Refusal::none) {
                best = &song;
                best_distance = distance;
            }
        }
        benchmark::DoNotOptimize(best);
    }
}
BENCHMARK(BM_NextSongFullScan)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures the index of a new pool, which a program makes when its crate changes.
void BM_MakePool(benchmark::State& state) {
    const auto songs = test::random_songs(static_cast<dc::usize>(state.range(0)));
    for (auto _ : state) {
        const SongPool pool(songs);
        benchmark::DoNotOptimize(pool.songs().data());
    }
}
BENCHMARK(BM_MakePool)->Arg(10'000)->Arg(100'000)->Unit(benchmark::kMillisecond);

/// Measures one title question with four answers. The wrong answers come from the index of the similar songs.
void BM_QuizQuestion(benchmark::State& state) {
    const QuizSongs songs(dc::venue::test::quiz_songs(static_cast<dc::usize>(state.range(0))));
    std::mt19937 random(1);
    for (auto _ : state) {
        benchmark::DoNotOptimize(
            QuestionSource::of(QuizKind::title)->make(songs, random() % songs.songs().size(), 15'000, random));
    }
}
BENCHMARK(BM_QuizQuestion)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures the search for the 12 most similar songs with a read of all the songs, to compare with BM_QuizQuestion.
void BM_QuizReadAll(benchmark::State& state) {
    const QuizSongs songs(dc::venue::test::quiz_songs(static_cast<dc::usize>(state.range(0))));
    std::mt19937 random(1);
    std::vector<std::pair<s64, const QuizSong*>> all(songs.songs().size());
    for (auto _ : state) {
        const QuizSong& song = songs.songs()[random() % songs.songs().size()];
        std::ranges::transform(songs.songs(), all.begin(), [&](const QuizSong& other) {
            const s64 years = std::abs(other.year - song.year);
            return std::pair(other.genre == song.genre ? years : years + 1000, &other);
        });
        std::nth_element(all.begin(), all.begin() + 12, all.end());
        benchmark::DoNotOptimize(all.data());
    }
}
BENCHMARK(BM_QuizReadAll)->Arg(10'000)->Arg(100'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures a round of 10 questions of three kinds.
void BM_QuizRound(benchmark::State& state) {
    const QuizSongs songs(dc::venue::test::quiz_songs(static_cast<dc::usize>(state.range(0))));
    dc::u32 seed = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(make_questions(songs, {}, ++seed));
    }
}
BENCHMARK(BM_QuizRound)->Arg(10'000)->Arg(1'000'000)->Unit(benchmark::kMicrosecond);

/// Measures the answers of all the phones to one question in a file, as at a real night. The time is for one answer.
void BM_QuizAnswers(benchmark::State& state) {
    const dc::db::test::DatabaseFile file("venue_quiz_bench");
    dc::db::Config config;
    config.file = file.path();
    const NightId night =
        NightStore::open(config, "bench").value()->add_night({0, "Night", "Venue", 0, block_ms}).value();
    auto guests = GuestStore::open(config, "bench").value();
    auto store = QuizStore::open(config, "bench").value();
    std::vector<PhoneId> phones;
    for (s64 i = 0; i < state.range(0); ++i) {
        phones.push_back(guests->visit(night, "key" + std::to_string(i)).value().id);
    }
    const std::vector<QuizQuestion> questions{dc::venue::test::quiz_question("Q")};
    (void)store->add_round({0, night, 0, "Round"}, questions);
    const QuizQuestionId question = store->plan(night).value().questions[0].id;
    for (auto _ : state) {
        state.PauseTiming();
        (void)store->show_answer(night, question, 0);
        (void)store->ask_again(night, question);
        (void)store->ask(night, question, 0);
        state.ResumeTiming();
        for (const PhoneId phone : phones) {
            benchmark::DoNotOptimize(store->answer(night, {question, phone, 1, 5}));
        }
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_QuizAnswers)->Arg(200)->Arg(1000)->Unit(benchmark::kMillisecond);

/// Measures the table of the points after 30 questions.
void BM_QuizTable(benchmark::State& state) {
    QuizPlan plan;
    plan.rounds.push_back({1, 1, 1, "Round"});
    std::vector<QuizAnswer> answers;
    std::vector<QuizPlayer> players;
    for (s64 phone = 1; phone <= state.range(0); ++phone) {
        players.push_back({phone, "Guest " + std::to_string(phone), false});
    }
    for (s64 i = 1; i <= 30; ++i) {
        QuizQuestion q = dc::venue::test::quiz_question("Q");
        q.id = i;
        q.round = 1;
        q.state = QuizState::shown;
        q.opens_ms = i * 20'000;
        plan.questions.push_back(q);
        for (const QuizPlayer& player : players) {
            answers.push_back({i, player.phone, (player.phone + i) % 4, q.opens_ms + player.phone * 7 % 10'000});
        }
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(quiz_table(plan, answers, players));
    }
}
BENCHMARK(BM_QuizTable)->Arg(200)->Arg(1000)->Unit(benchmark::kMicrosecond);

}  // namespace

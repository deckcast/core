// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night_store.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <memory>
#include <utility>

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

}  // namespace

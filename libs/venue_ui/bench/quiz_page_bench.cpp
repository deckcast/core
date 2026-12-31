// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the page of the quiz host while the guests answer: the work of a tick, and the picture of the page.

#include "../tests/quiz_page_window.hpp"

#include <deckcast/app/application.hpp>

#include <benchmark/benchmark.h>

#include "database_file.hpp"

#include <string>
#include <vector>

namespace {

namespace test = dc::venue_ui::test;

/// A page with a round of 20 questions. The second one is open, and 200 players answered the first one.
struct BusyQuiz {
    /// Asks the questions.
    BusyQuiz() {
        window.add_round(std::vector(20, test::written("Name this song", {"One", "Two", "Three", "Four"})));
        (void)window.click("Start the round");
        window.run(8100);
        for (dc::s64 player = 0; player < 200; ++player) {
            window.answer(("Player " + std::to_string(player)).c_str(), player % 4);
        }
        (void)window.click("Show the answer now");
        window.run(11'100);
    }

    dc::db::test::DatabaseFile file{"quiz_page_bench"};
    test::QuizPageWindow window{file.config(), dc::ui::Theme::make(dc::ui::Product::vox, dc::ui::Mode::dark)};
};

/// Measures a tick that looks for changes and finds none, with the worker thread.
void BM_QuizTick(benchmark::State& state) {
    BusyQuiz busy;
    const dc::s64 start = busy.window.now;
    for (auto _ : state) {
        busy.window.now = busy.window.now == start ? start + 1000 : start;  // Each tick is one second from the last.
        busy.window.page.tick();
        busy.window.queue.settle(busy.window.page.link());
    }
}
BENCHMARK(BM_QuizTick)->UseRealTime()->Unit(benchmark::kMicrosecond);

/// Measures a full read of the quiz, which comes after an answer.
void BM_QuizRead(benchmark::State& state) {
    BusyQuiz busy;
    for (auto _ : state) {
        busy.window.page.link().show(busy.window.night);
        busy.window.queue.settle(busy.window.page.link());
    }
}
BENCHMARK(BM_QuizRead)->UseRealTime()->Unit(benchmark::kMicrosecond);

/// Measures the layout and the picture of the page with the CPU renderer.
void BM_DrawQuizPage(benchmark::State& state) {
    BusyQuiz busy;
    for (auto _ : state) {
        auto picture = dc::app::draw_root(busy.window.root, {1200, 860}, 1.0F);
        benchmark::DoNotOptimize(picture);
    }
}
BENCHMARK(BM_DrawQuizPage)->Unit(benchmark::kMillisecond);

}  // namespace

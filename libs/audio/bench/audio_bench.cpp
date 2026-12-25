// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/audio/input_buffer.hpp>
#include <deckcast/audio/mixer.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::u16;
using dc::u32;
using dc::u64;
using dc::usize;

namespace {

constexpr u32 rate = 48000;

/// A FrameReader that repeats one second of stereo audio with no end, so that a benchmark does not
/// reach the end of the audio. It copies from a table, so it is fast.
class LoopReader final : public dc::audio::FrameReader {
public:
    /// Makes the table.
    LoopReader() : table_(static_cast<usize>(rate) * 2) {
        for (usize i = 0; i < table_.size(); ++i) {
            table_[i] = 0.25F * static_cast<f32>(std::sin(static_cast<f64>(i) * 0.05));
        }
    }

    /// Gives 48 kHz.
    [[nodiscard]] u32 sample_rate() const noexcept override { return rate; }

    /// Gives 2 channels.
    [[nodiscard]] u16 channels() const noexcept override { return 2; }

    /// Gives no length, because the audio does not end.
    [[nodiscard]] std::optional<s64> length() const noexcept override { return std::nullopt; }

    /// Copies the next frames from the table.
    [[nodiscard]] dc::Result<usize> read(std::span<f32> interleaved) override {
        const usize frames = interleaved.size() / 2;
        for (usize f = 0; f < frames; ++f) {
            const usize at = (position_ + f) % rate;
            interleaved[f * 2] = table_[at * 2];
            interleaved[f * 2 + 1] = table_[at * 2 + 1];
        }
        position_ = (position_ + frames) % rate;
        return frames;
    }

    /// Moves to a frame in the table.
    [[nodiscard]] dc::Result<void> seek(s64 frame) override {
        position_ = static_cast<usize>(frame % rate);
        return {};
    }

private:
    std::vector<f32> table_;
    usize position_{0};
};

/// Makes a player that plays a LoopReader, with a full buffer.
std::unique_ptr<dc::audio::Player> make_player() {
    auto player = std::make_unique<dc::audio::Player>(dc::audio::PlayerConfig{rate, 2, 32768});
    (void)player->load(std::make_unique<LoopReader>());
    (void)player->wait_until_buffered(std::chrono::seconds(5));
    player->play();
    return player;
}

/// Waits, with the timer stopped, until the loaders have refilled the buffers. A benchmark calls
/// render() much faster than real time, so without this the loader cannot keep up and the benchmark
/// measures silence. The "underruns" counter must stay 0.
void refill(benchmark::State& state, const std::vector<dc::audio::Player*>& players, usize frames) {
    bool low = false;
    for (const auto* player : players) {
        low = low || player->buffered_frames() < frames * 4;
    }
    if (!low) {
        return;
    }
    state.PauseTiming();
    for (const auto* player : players) {
        while (player->buffered_frames() < player->capacity_frames() / 2) {
            std::this_thread::yield();
        }
    }
    state.ResumeTiming();
}

/// Measures Player::render for one period.
void BM_PlayerRender(benchmark::State& state) {
    const auto frames = static_cast<usize>(state.range(0));
    auto player = make_player();
    const std::vector<dc::audio::Player*> players{player.get()};
    std::vector<f32> out(frames * 2);
    for (auto _ : state) {
        refill(state, players, frames);
        player->render(out, 2);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
    state.counters["underruns"] = static_cast<f64>(player->underruns());
}
BENCHMARK(BM_PlayerRender)->Arg(64)->Arg(256)->Arg(1024);

/// Measures Mixer::render with four players, as on a four-deck DJ mixer.
void BM_MixerFourPlayers(benchmark::State& state) {
    const auto frames = static_cast<usize>(state.range(0));
    std::vector<std::unique_ptr<dc::audio::Player>> players;
    std::vector<dc::audio::Player*> pointers;
    dc::audio::Mixer mixer(frames * 2);
    for (int i = 0; i < 4; ++i) {
        players.push_back(make_player());
        pointers.push_back(players.back().get());
        (void)mixer.add(*players.back());
    }
    std::vector<f32> out(frames * 2);
    for (auto _ : state) {
        refill(state, pointers, frames);
        mixer.render(out, 2);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
    u64 underruns = 0;
    for (const auto& player : players) {
        underruns += player->underruns();
    }
    state.counters["underruns"] = static_cast<f64>(underruns);
}
BENCHMARK(BM_MixerFourPlayers)->Arg(256);

/// Measures one mono microphone from the input device to a stereo output, in blocks of 480 frames.
void BM_InputBuffer(benchmark::State& state) {
    dc::audio::InputBuffer buffer(dc::audio::InputBufferConfig{});
    const std::vector<f32> in(480, 0.1F);
    std::vector<f32> out(480 * 2);
    for (auto _ : state) {
        buffer.capture(in, 1);
        buffer.render(out, 2);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations() * 480);
}
BENCHMARK(BM_InputBuffer);

}  // namespace

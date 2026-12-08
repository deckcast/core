// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/audio/mixer.hpp>
#include <deckcast/audio/player.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace {

constexpr std::uint32_t rate = 48000;

/// A FrameReader that repeats one second of stereo audio with no end, so that a benchmark does not
/// reach the end of the audio. It copies from a table, so it is fast.
class LoopReader final : public dc::audio::FrameReader {
public:
    /// Makes the table.
    LoopReader() : table_(static_cast<std::size_t>(rate) * 2) {
        for (std::size_t i = 0; i < table_.size(); ++i) {
            table_[i] = 0.25F * static_cast<float>(std::sin(static_cast<double>(i) * 0.05));
        }
    }

    /// Gives 48 kHz.
    [[nodiscard]] std::uint32_t sample_rate() const noexcept override { return rate; }

    /// Gives 2 channels.
    [[nodiscard]] std::uint16_t channels() const noexcept override { return 2; }

    /// Gives no length, because the audio does not end.
    [[nodiscard]] std::optional<std::int64_t> length() const noexcept override { return std::nullopt; }

    /// Copies the next frames from the table.
    [[nodiscard]] dc::Result<std::size_t> read(std::span<float> interleaved) override {
        const std::size_t frames = interleaved.size() / 2;
        for (std::size_t f = 0; f < frames; ++f) {
            const std::size_t at = (position_ + f) % rate;
            interleaved[f * 2] = table_[at * 2];
            interleaved[f * 2 + 1] = table_[at * 2 + 1];
        }
        position_ = (position_ + frames) % rate;
        return frames;
    }

    /// Moves to a frame in the table.
    [[nodiscard]] dc::Result<void> seek(std::int64_t frame) override {
        position_ = static_cast<std::size_t>(frame % rate);
        return {};
    }

private:
    std::vector<float> table_;
    std::size_t position_{0};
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
void refill(benchmark::State& state, const std::vector<dc::audio::Player*>& players, std::size_t frames) {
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
    const auto frames = static_cast<std::size_t>(state.range(0));
    auto player = make_player();
    const std::vector<dc::audio::Player*> players{player.get()};
    std::vector<float> out(frames * 2);
    for (auto _ : state) {
        refill(state, players, frames);
        player->render(out, 2);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
    state.counters["underruns"] = static_cast<double>(player->underruns());
}
BENCHMARK(BM_PlayerRender)->Arg(64)->Arg(256)->Arg(1024);

/// Measures Mixer::render with four players, as on a four-deck DJ mixer.
void BM_MixerFourPlayers(benchmark::State& state) {
    const auto frames = static_cast<std::size_t>(state.range(0));
    std::vector<std::unique_ptr<dc::audio::Player>> players;
    std::vector<dc::audio::Player*> pointers;
    dc::audio::Mixer mixer(frames * 2);
    for (int i = 0; i < 4; ++i) {
        players.push_back(make_player());
        pointers.push_back(players.back().get());
        (void)mixer.add(*players.back());
    }
    std::vector<float> out(frames * 2);
    for (auto _ : state) {
        refill(state, pointers, frames);
        mixer.render(out, 2);
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
    std::uint64_t underruns = 0;
    for (const auto& player : players) {
        underruns += player->underruns();
    }
    state.counters["underruns"] = static_cast<double>(underruns);
}
BENCHMARK(BM_MixerFourPlayers)->Arg(256);

}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Plays one FrameReader (a file or audio in memory). A loader thread reads the audio before it is
/// needed and sends it to the audio thread through a lock-free ring buffer. render() is real-time safe.

#include <deckcast/audio/frame_reader.hpp>
#include <deckcast/audio/source.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/ring_buffer.hpp>
#include <deckcast/dsp/gain.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

namespace dc::audio {

/// The largest channel count that a Player can play.
inline constexpr std::uint16_t max_player_channels = 8;

/// The settings of a Player.
struct PlayerConfig {
    std::uint32_t sample_rate{48000};  ///< The sample rate of the output. Readers must have this rate.
    std::uint16_t channels{2};         ///< The channel count of the output, 1 to max_player_channels.
    std::size_t buffer_frames{65536};  ///< How many frames the loader reads before they are needed.
};

/// Plays one FrameReader. Call render() on the audio thread. Call all other functions on one
/// control thread (for example the UI thread).
class Player final : public AudioSource {
public:
    /// Makes a player with no audio. This allocates the buffer.
    explicit Player(PlayerConfig config = {});

    /// Stops the loader thread.
    ~Player() override;

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /// Gives the settings of the player.
    [[nodiscard]] const PlayerConfig& config() const noexcept { return config_; }

    /// Replaces the audio with a new reader and moves to frame 0. The player does not start to play.
    /// The sample rate of the reader must be the same as the sample rate of the player. A mono reader
    /// plays on all channels. Other channel counts play on the channels that the output has.
    [[nodiscard]] Result<void> load(std::unique_ptr<FrameReader> reader);

    /// Removes the audio. The player gives silence. wait_until_buffered() then gives false.
    void unload();

    /// Starts to play.
    void play() noexcept { playing_.store(true, std::memory_order_release); }

    /// Stops to play. The position does not change.
    void pause() noexcept { playing_.store(false, std::memory_order_release); }

    /// Tells if the player plays.
    [[nodiscard]] bool playing() const noexcept { return playing_.load(std::memory_order_acquire); }

    /// Moves to a frame. Audio from the new frame starts when the loader has read it.
    void seek(std::int64_t frame) noexcept;

    /// Gives the frame that plays next.
    [[nodiscard]] std::int64_t position() const noexcept;

    /// Gives the length of the audio in frames, when it is known.
    [[nodiscard]] std::optional<std::int64_t> length() const noexcept;

    /// Tells if the audio played to its end.
    [[nodiscard]] bool ended() const noexcept;

    /// Sets the output gain. The change is smooth (a ramp of 64 frames).
    void set_gain(float gain) noexcept { gain_target_.store(gain, std::memory_order_relaxed); }

    /// Gives the number of times that the audio thread needed audio that the loader did not have.
    [[nodiscard]] std::uint64_t underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }

    /// Gives about how many frames the loader has read ahead (an upper limit). Use it for a buffer
    /// display. After a seek it can include old frames until the audio thread removes them.
    [[nodiscard]] std::size_t buffered_frames() const noexcept { return ring_.size() * frames_per_block_; }

    /// Gives the number of frames that the buffer can hold.
    [[nodiscard]] std::size_t capacity_frames() const noexcept { return ring_.capacity() * frames_per_block_; }

    /// Waits until the buffer is full or the loader is at the end of the audio, after load() or seek().
    /// Gives false when the time passes first. The audio thread must run (or render() must be called)
    /// after a seek, because it removes the old audio from the buffer.
    [[nodiscard]] bool wait_until_buffered(std::chrono::milliseconds timeout) const;

    /// Gives the last error from the loader thread, when there is one.
    [[nodiscard]] std::optional<Error> last_error() const;

    /// Writes the next frames to interleaved. Real-time safe.
    void render(std::span<float> interleaved, std::size_t channels) noexcept override;

private:
    /// The number of samples in one block of the buffer.
    static constexpr std::size_t block_samples = 2048;

    /// One part of the audio, from the loader thread to the audio thread.
    struct Block {
        std::uint64_t epoch;                    ///< The load or seek that the block is for.
        std::int64_t start_frame;               ///< The frame of the first sample.
        std::uint32_t frames;                   ///< The number of frames. 0 with end set means the end.
        bool end;                               ///< The block marks the end of the audio.
        std::array<float, block_samples> data;  ///< Interleaved samples with config.channels channels.
    };

    /// Starts the loader thread for the current reader.
    void start_loader();

    /// Stops the loader thread and waits for it.
    void stop_loader();

    /// The body of the loader thread.
    void loader_main();

    /// Keeps an error from the loader thread.
    void set_error(Error error);

    /// Removes blocks of old loads and seeks, and makes the first current block ready.
    bool next_block(std::uint64_t epoch) noexcept;

    PlayerConfig config_;
    std::size_t frames_per_block_;
    RingBuffer<Block> ring_;

    std::unique_ptr<FrameReader> reader_;
    std::thread loader_;
    std::atomic<bool> stop_{false};

    std::atomic<std::uint64_t> epoch_{1};
    std::atomic<std::int64_t> seek_target_{0};
    std::atomic<std::uint64_t> ready_epoch_{0};
    std::atomic<std::uint64_t> ended_epoch_{0};
    std::atomic<std::uint64_t> played_epoch_{0};
    std::atomic<std::int64_t> position_{0};
    std::atomic<std::int64_t> length_{-1};
    std::atomic<bool> playing_{false};
    std::atomic<bool> loaded_{false};
    std::atomic<float> gain_target_{1.0F};
    std::atomic<std::uint64_t> underruns_{0};

    mutable std::mutex error_mutex_;
    std::optional<Error> error_;

    // Audio thread state.
    Block current_{};
    bool have_block_{false};
    std::uint32_t offset_{0};
    float last_gain_{1.0F};
    dsp::GainRamp ramp_{1.0F, 64};
};

}  // namespace dc::audio

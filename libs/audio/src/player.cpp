// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/player.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace dc::audio {

namespace {

/// Gives the number of blocks that hold buffer_frames frames, with a minimum of 4.
std::size_t block_count(std::size_t buffer_frames, std::size_t frames_per_block) noexcept {
    return std::max<std::size_t>(4, (buffer_frames + frames_per_block - 1) / frames_per_block);
}

/// Copies frames from one channel layout to another. A mono source goes to all target channels.
/// Other sources go to the same channel numbers, and the target channels that are left get silence.
void map_channels(const float* source, std::size_t source_channels, float* target, std::size_t target_channels,
                  std::size_t frames) noexcept {
    if (source_channels == target_channels) {
        std::copy(source, source + frames * source_channels, target);
        return;
    }
    for (std::size_t f = 0; f < frames; ++f) {
        const float* in = source + f * source_channels;
        float* out = target + f * target_channels;
        for (std::size_t c = 0; c < target_channels; ++c) {
            if (source_channels == 1) {
                out[c] = in[0];
            } else {
                out[c] = c < source_channels ? in[c] : 0.0F;
            }
        }
    }
}

}  // namespace

/// Makes a player with no audio and allocates the buffer.
Player::Player(PlayerConfig config)
    : config_(config),
      frames_per_block_(block_samples / std::clamp<std::size_t>(config.channels, 1, max_player_channels)),
      ring_(block_count(config.buffer_frames, frames_per_block_)) {
    config_.channels = static_cast<std::uint16_t>(std::clamp<std::size_t>(config_.channels, 1, max_player_channels));
}

/// Stops the loader thread.
Player::~Player() {
    stop_loader();
}

/// Replaces the audio with a new reader and moves to frame 0.
Result<void> Player::load(std::unique_ptr<FrameReader> reader) {
    if (!reader) {
        return fail(ErrorCode::invalid_argument, "The reader is null");
    }
    if (reader->sample_rate() != config_.sample_rate) {
        return fail(ErrorCode::invalid_argument,
                    "The reader has the sample rate " + std::to_string(reader->sample_rate()) +
                        " Hz, but the player has " + std::to_string(config_.sample_rate) + " Hz");
    }
    if (reader->channels() == 0) {
        return fail(ErrorCode::invalid_argument, "The reader has no channels");
    }
    stop_loader();
    pause();
    {
        const std::lock_guard lock(error_mutex_);
        error_.reset();
    }
    reader_ = std::move(reader);
    loaded_.store(true, std::memory_order_relaxed);
    length_.store(reader_->length().value_or(-1), std::memory_order_relaxed);
    seek(0);
    start_loader();
    return {};
}

/// Removes the audio.
void Player::unload() {
    stop_loader();
    pause();
    reader_.reset();
    loaded_.store(false, std::memory_order_relaxed);
    length_.store(-1, std::memory_order_relaxed);
    seek(0);
}

/// Moves to a frame.
void Player::seek(std::int64_t frame) noexcept {
    frame = std::max<std::int64_t>(frame, 0);
    seek_target_.store(frame, std::memory_order_relaxed);
    epoch_.fetch_add(1, std::memory_order_acq_rel);
}

/// Gives the frame that plays next.
std::int64_t Player::position() const noexcept {
    const std::uint64_t epoch = epoch_.load(std::memory_order_acquire);
    if (played_epoch_.load(std::memory_order_acquire) == epoch) {
        return position_.load(std::memory_order_relaxed);
    }
    return seek_target_.load(std::memory_order_relaxed);
}

/// Gives the length of the audio in frames, when it is known.
std::optional<std::int64_t> Player::length() const noexcept {
    const std::int64_t length = length_.load(std::memory_order_relaxed);
    if (length < 0) {
        return std::nullopt;
    }
    return length;
}

/// Tells if the audio played to its end.
bool Player::ended() const noexcept {
    return ended_epoch_.load(std::memory_order_acquire) == epoch_.load(std::memory_order_acquire);
}

/// Waits until the buffer is full or the loader is at the end of the audio.
bool Player::wait_until_buffered(std::chrono::milliseconds timeout) const {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (ready_epoch_.load(std::memory_order_acquire) != epoch_.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

/// Gives the last error from the loader thread.
std::optional<Error> Player::last_error() const {
    const std::lock_guard lock(error_mutex_);
    return error_;
}

/// Keeps an error from the loader thread.
void Player::set_error(Error error) {
    const std::lock_guard lock(error_mutex_);
    error_ = std::move(error);
}

/// Starts the loader thread for the current reader.
void Player::start_loader() {
    stop_.store(false, std::memory_order_relaxed);
    loader_ = std::thread([this] { loader_main(); });
}

/// Stops the loader thread and waits for it.
void Player::stop_loader() {
    if (loader_.joinable()) {
        stop_.store(true, std::memory_order_relaxed);
        loader_.join();
    }
}

/// The body of the loader thread: reads blocks ahead of the audio thread and handles seeks.
void Player::loader_main() {
    const std::size_t source_channels = reader_->channels();
    std::vector<float> scratch(frames_per_block_ * source_channels);
    std::uint64_t loaded_epoch = 0;
    std::int64_t next_frame = 0;
    std::size_t pushed = 0;
    bool at_end = false;
    Block block{};

    while (!stop_.load(std::memory_order_relaxed)) {
        const std::uint64_t epoch = epoch_.load(std::memory_order_acquire);
        if (epoch != loaded_epoch) {
            next_frame = seek_target_.load(std::memory_order_relaxed);
            loaded_epoch = epoch;
            pushed = 0;
            at_end = false;
            if (auto moved = reader_->seek(next_frame); !moved) {
                set_error(moved.error());
            }
        }

        if (at_end || ring_.free_space() == 0) {
            // The buffer is ready when it holds only blocks of this epoch, or when the end is in it.
            if (at_end || pushed >= ring_.capacity()) {
                ready_epoch_.store(loaded_epoch, std::memory_order_release);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        block.epoch = loaded_epoch;
        block.start_frame = next_frame;
        block.end = false;
        auto frames = reader_->read(scratch);
        if (!frames) {
            set_error(frames.error());
        }
        const std::size_t count = frames ? frames.value() : 0;
        if (count == 0) {
            block.frames = 0;
            block.end = true;
            at_end = true;
        } else {
            map_channels(scratch.data(), source_channels, block.data.data(), config_.channels, count);
            block.frames = static_cast<std::uint32_t>(count);
            next_frame += static_cast<std::int64_t>(count);
        }
        if (ring_.push(block)) {
            ++pushed;
        }
    }
}

/// Removes blocks of old loads and seeks, and makes the first block of this epoch the current block.
bool Player::next_block(std::uint64_t epoch) noexcept {
    if (have_block_ && current_.epoch == epoch) {
        return true;
    }
    have_block_ = false;
    while (ring_.pop(current_)) {
        if (current_.epoch == epoch) {
            have_block_ = true;
            offset_ = 0;
            return true;
        }
    }
    return false;
}

/// Writes the next frames to interleaved. Real-time safe.
void Player::render(std::span<float> interleaved, std::size_t channels) noexcept {
    const std::uint64_t epoch = epoch_.load(std::memory_order_acquire);
    const float gain = gain_target_.load(std::memory_order_relaxed);
    if (gain != last_gain_) {
        ramp_.set_target(gain);
        last_gain_ = gain;
    }

    if (channels == 0) {
        return;
    }
    const std::size_t frames = interleaved.size() / channels;
    std::size_t done = 0;
    bool reached_end = false;

    // Remove old blocks also when paused, so that the loader has space for the new position.
    const bool available = next_block(epoch);

    if (playing()) {
        while (done < frames && next_block(epoch)) {
            if (current_.end && offset_ >= current_.frames) {
                reached_end = true;
                break;
            }
            const std::size_t count = std::min<std::size_t>(frames - done, current_.frames - offset_);
            map_channels(current_.data.data() + std::size_t{offset_} * config_.channels, config_.channels,
                         interleaved.data() + done * channels, channels, count);
            offset_ += static_cast<std::uint32_t>(count);
            done += count;
            position_.store(current_.start_frame + offset_, std::memory_order_relaxed);
            played_epoch_.store(epoch, std::memory_order_release);
            if (offset_ >= current_.frames && !current_.end) {
                have_block_ = false;
            }
        }
        if (reached_end) {
            ended_epoch_.store(epoch, std::memory_order_release);
        } else if (done < frames && loaded_.load(std::memory_order_relaxed)) {
            underruns_.fetch_add(1, std::memory_order_relaxed);
        }
    } else if (available && current_.end && offset_ >= current_.frames) {
        ended_epoch_.store(epoch, std::memory_order_release);
    }

    std::fill(interleaved.begin() + static_cast<std::ptrdiff_t>(done * channels), interleaved.end(), 0.0F);
    ramp_.process(interleaved, channels);
}

}  // namespace dc::audio

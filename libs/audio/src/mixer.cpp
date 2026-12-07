// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/mixer.hpp>

#include <algorithm>
#include <thread>

namespace dc::audio {

/// Makes a mixer with a work buffer of scratch_samples samples.
Mixer::Mixer(std::size_t scratch_samples) : scratch_(std::max<std::size_t>(scratch_samples, 256)) {
    for (auto& slot : slots_) {
        slot.store(nullptr, std::memory_order_relaxed);
    }
}

/// Adds a source to the first empty slot.
bool Mixer::add(AudioSource& source) noexcept {
    for (const auto& slot : slots_) {
        if (slot.load(std::memory_order_acquire) == &source) {
            return false;
        }
    }
    for (auto& slot : slots_) {
        if (slot.load(std::memory_order_acquire) == nullptr) {
            slot.store(&source, std::memory_order_release);
            return true;
        }
    }
    return false;
}

/// Removes a source, then waits until the audio thread is not in a render() that can use it.
bool Mixer::remove(AudioSource& source) noexcept {
    bool found = false;
    for (auto& slot : slots_) {
        if (slot.load(std::memory_order_acquire) == &source) {
            slot.store(nullptr, std::memory_order_seq_cst);
            found = true;
        }
    }
    if (!found) {
        return false;
    }
    // A render() that started before the store can still use the source. Wait until it ends.
    const std::uint64_t seen = renders_.load(std::memory_order_seq_cst);
    if ((seen & 1U) != 0U) {
        while (renders_.load(std::memory_order_acquire) == seen) {
            std::this_thread::yield();
        }
    }
    return true;
}

/// Gives the number of sources.
std::size_t Mixer::size() const noexcept {
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(), [](const auto& slot) {
        return slot.load(std::memory_order_acquire) != nullptr;
    }));
}

/// Writes the sum of all sources to interleaved.
void Mixer::render(std::span<float> interleaved, std::size_t channels) noexcept {
    renders_.fetch_add(1, std::memory_order_seq_cst);
    std::fill(interleaved.begin(), interleaved.end(), 0.0F);
    if (channels != 0) {
        const std::size_t part_frames = scratch_.size() / channels;
        const std::size_t frames = interleaved.size() / channels;
        for (const auto& slot : slots_) {
            AudioSource* source = slot.load(std::memory_order_seq_cst);
            if (source == nullptr) {
                continue;
            }
            for (std::size_t first = 0; first < frames; first += part_frames) {
                const std::size_t count = std::min(part_frames, frames - first) * channels;
                const std::span<float> part(scratch_.data(), count);
                source->render(part, channels);
                float* out = interleaved.data() + first * channels;
                for (std::size_t i = 0; i < count; ++i) {
                    out[i] += part[i];
                }
            }
        }
    }
    renders_.fetch_add(1, std::memory_order_seq_cst);
}

}  // namespace dc::audio

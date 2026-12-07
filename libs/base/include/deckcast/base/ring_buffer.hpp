// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A lock-free ring buffer for one producer thread and one consumer thread.
/// It is safe to use on the audio thread: push and pop do not lock or allocate.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
#include <type_traits>

namespace dc {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)  // The padding from alignas(64) is intended: it stops false sharing.
#endif

/// A single-producer, single-consumer queue of fixed capacity.
/// One thread calls the write functions. One other thread calls the read functions.
template <class T>
class RingBuffer {
    static_assert(std::is_trivially_copyable_v<T>, "RingBuffer needs a trivially copyable type");

public:
    /// Makes a buffer that holds at least min_capacity items.
    /// The capacity is rounded up to a power of two. This allocates, so call it before real-time use.
    explicit RingBuffer(std::size_t min_capacity)
        : capacity_(round_up(min_capacity)), mask_(capacity_ - 1), items_(new T[capacity_]) {}

    /// Gives the number of items that the buffer can hold.
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    /// Gives the number of items that the consumer can read now.
    [[nodiscard]] std::size_t size() const noexcept {
        return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire);
    }

    /// Gives the number of items that the producer can write now.
    [[nodiscard]] std::size_t free_space() const noexcept { return capacity_ - size(); }

    /// Writes one item. Producer thread only. Returns false when the buffer is full.
    bool push(const T& item) noexcept { return write(std::span<const T>(&item, 1)) == 1; }

    /// Reads one item. Consumer thread only. Returns false when the buffer is empty.
    bool pop(T& item) noexcept { return read(std::span<T>(&item, 1)) == 1; }

    /// Writes as many items from source as there is space for. Producer thread only.
    /// Returns the number of items written.
    std::size_t write(std::span<const T> source) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t count = std::min(source.size(), capacity_ - (head - tail));
        for (std::size_t i = 0; i < count; ++i) {
            items_[(head + i) & mask_] = source[i];
        }
        head_.store(head + count, std::memory_order_release);
        return count;
    }

    /// Reads up to target.size() items into target. Consumer thread only.
    /// Returns the number of items read.
    std::size_t read(std::span<T> target) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t count = std::min(target.size(), head - tail);
        for (std::size_t i = 0; i < count; ++i) {
            target[i] = items_[(tail + i) & mask_];
        }
        tail_.store(tail + count, std::memory_order_release);
        return count;
    }

private:
    /// Gives the smallest power of two that is not less than n, and not less than 2.
    static std::size_t round_up(std::size_t n) noexcept {
        std::size_t result = 2;
        while (result < n) {
            result <<= 1U;
        }
        return result;
    }

    std::size_t capacity_;
    std::size_t mask_;
    std::unique_ptr<T[]> items_;
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace dc

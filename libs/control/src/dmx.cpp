// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/dmx.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace dc::control {

namespace {

/// The longest time between two calls of LightPort::poll().
constexpr s64 poll_ms = 250;

/// Gives the time of the steady clock.
s64 steady_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

/// Corrects options that cannot work.
LightOutputOptions checked(LightOutputOptions options) {
    options.universes = std::max<usize>(options.universes, 1);
    return options;
}

}  // namespace

/// Makes the frames with 0 in all the channels.
LightOutput::LightOutput(std::unique_ptr<LightPort> port, LightOutputOptions options)
    : port_(std::move(port)),
      options_(checked(options)),
      sending_(options_.universes),
      frames_(options_.universes),
      dark_(options_.universes) {}

/// Stops the thread before the members go away.
LightOutput::~LightOutput() {
    stop();
}

/// Clears the state of the last run, then starts the thread.
void LightOutput::start() {
    {
        const std::lock_guard lock(mutex_);
        if (running_) {
            return;
        }
        running_ = true;
        changed_ = true;
        status_ = {LightState::searching, {}, {}, 0};
    }
    retry_at_ = 0;
    if (options_.threaded) {
        thread_ = std::thread([this] { run(); });
    }
}

/// Waits for the thread, then closes the port.
void LightOutput::stop() {
    {
        const std::lock_guard lock(mutex_);
        running_ = false;
        wake_.notify_all();
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    if (std::exchange(open_, false)) {
        port_->close();
    }
    sent_ = false;
    const std::lock_guard lock(mutex_);
    status_.state = LightState::off;
    status_.devices.clear();
    status_.message.clear();
}

/// Changes the frames that go out when there is no blackout.
void LightOutput::set_frame(usize universe, const DmxFrame& frame) {
    const std::lock_guard lock(mutex_);
    store(frames_, universe, frame, !blackout_);
}

/// Changes the frames that go out during a blackout.
void LightOutput::set_dark_frame(usize universe, const DmxFrame& frame) {
    const std::lock_guard lock(mutex_);
    store(dark_, universe, frame, blackout_);
}

/// Does nothing for equal values, so that a program can call it for each picture of its window.
void LightOutput::store(std::vector<DmxFrame>& frames, usize universe, const DmxFrame& frame, bool shown) {
    if (universe >= frames.size() || frames[universe] == frame) {
        return;
    }
    frames[universe] = frame;
    if (shown) {
        change();
    }
}

/// Selects the frames.
void LightOutput::set_blackout(bool on) {
    const std::lock_guard lock(mutex_);
    if (std::exchange(blackout_, on) != on) {
        change();
    }
}

/// Reads the value with the lock.
bool LightOutput::blackout() const {
    const std::lock_guard lock(mutex_);
    return blackout_;
}

/// Gives a copy.
LightStatus LightOutput::status() const {
    const std::lock_guard lock(mutex_);
    return status_;
}

/// Keeps the change for the next step, also while a step runs.
void LightOutput::change() {
    changed_ = true;
    woken_ = true;
    wake_.notify_all();
}

/// Keeps the message for status().
s64 LightOutput::fail_port(const Error& error, s64 now_ms) {
    port_->close();
    open_ = false;
    sent_ = false;
    retry_at_ = now_ms + options_.retry_ms;
    const std::lock_guard lock(mutex_);
    status_.state = LightState::searching;
    status_.devices.clear();
    status_.message = error.message;
    return retry_at_;
}

/// Opens the port, lets it look for devices, then sends the frames when it is time. It does not hold the mutex while
/// the port works, because a port can wait for its device.
s64 LightOutput::step(s64 now_ms) {
    if (!open_) {
        if (now_ms < retry_at_) {
            return retry_at_;
        }
        if (const auto opened = port_->open(options_.universes); !opened) {
            return fail_port(opened.error(), now_ms);
        }
        open_ = true;
    }
    if (const auto polled = port_->poll(now_ms); !polled) {
        return fail_port(polled.error(), now_ms);
    }
    const LightDevices& found = port_->devices();
    const bool ready = !found.names.empty();
    {
        const std::lock_guard lock(mutex_);
        status_.state = ready ? LightState::ready : LightState::searching;
        if (status_.devices != found.names) {
            status_.devices = found.names;
        }
        status_.message = ready ? std::string() : found.hint;
        if (!ready) {
            sent_ = false;
            return now_ms + poll_ms;
        }
        const s64 due = !sent_ ? now_ms : sent_at_ + (changed_ ? options_.frame_ms : options_.repeat_ms);
        if (now_ms < due) {
            return std::min(due, now_ms + poll_ms);
        }
        sending_ = blackout_ ? dark_ : frames_;
        changed_ = false;
    }
    if (const auto sent = port_->send(sending_); !sent) {
        return fail_port(sent.error(), now_ms);
    }
    sent_ = true;
    sent_at_ = now_ms;
    const std::lock_guard lock(mutex_);
    ++status_.frames;
    return now_ms + std::min(changed_ ? options_.frame_ms : options_.repeat_ms, poll_ms);
}

/// Sleeps until the time of the next step or until a change. After a change, the step sends it or gives the time when
/// it can go out.
void LightOutput::run() {
    std::unique_lock lock(mutex_);
    while (running_) {
        woken_ = false;
        lock.unlock();
        const s64 now = steady_ms();
        const s64 next = step(now);
        lock.lock();
        wake_.wait_for(lock, std::chrono::milliseconds(next - now), [this] { return !running_ || woken_; });
    }
}

}  // namespace dc::control

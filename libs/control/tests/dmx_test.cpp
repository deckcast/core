// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/dmx.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <mutex>
#include <thread>

namespace dc::control {
namespace {

/// What a FakePort did, and what it must do. The test keeps it, because the output owns the port.
struct FakeState {
    mutable std::mutex mutex;
    bool can_open{true};
    bool has_device{true};
    bool send_fails{false};
    bool is_open{false};
    int opened{0};
    std::vector<std::vector<DmxFrame>> sent;

    /// Gives the number of frames that went out.
    [[nodiscard]] usize count() const {
        const std::lock_guard lock(mutex);
        return sent.size();
    }
};

/// A light port that keeps the frames.
class FakePort final : public LightPort {
public:
    /// Uses the state of the test.
    explicit FakePort(FakeState& state) : state_(state) {}
    /// Gives a name.
    [[nodiscard]] std::string name() const override { return "Fake"; }
    /// Opens when the test permits it.
    Result<void> open(usize /*universes*/) override {
        const std::lock_guard lock(state_.mutex);
        ++state_.opened;
        if (!state_.can_open) {
            return Error{ErrorCode::not_found, "No interface."};
        }
        state_.is_open = true;
        return {};
    }
    /// Gives one device when the test permits it.
    Result<void> poll(s64 /*now_ms*/) override {
        const std::lock_guard lock(state_.mutex);
        devices_.names = state_.has_device ? std::vector<std::string>{"Lamp"} : std::vector<std::string>{};
        devices_.hint = state_.has_device ? "" : "Connect a lamp.";
        return {};
    }
    /// Keeps the frames.
    Result<void> send(std::span<const DmxFrame> universes) override {
        const std::lock_guard lock(state_.mutex);
        if (state_.send_fails) {
            return Error{ErrorCode::io, "Lost."};
        }
        state_.sent.emplace_back(universes.begin(), universes.end());
        return {};
    }
    /// Notes that the port is closed.
    void close() noexcept override {
        const std::lock_guard lock(state_.mutex);
        state_.is_open = false;
    }

private:
    FakeState& state_;
};

/// Makes a frame with one value in all the channels.
DmxFrame full(u8 value) {
    DmxFrame out;
    out.fill(value);
    return out;
}

/// An output with no thread, and its port.
struct Rig {
    FakeState state;
    LightOutput output;

    /// Makes and starts the output.
    explicit Rig(usize universes = 1)
        : output(std::make_unique<FakePort>(state), {.universes = universes, .threaded = false}) {
        output.start();
    }
};

/// The first step sends. A change waits for the frame time, and a frame with no change goes out again later.
TEST(LightOutput, FrameTimes) {
    Rig rig;
    EXPECT_EQ(rig.output.status().state, LightState::searching);
    EXPECT_EQ(rig.output.step(1000), 1250);
    ASSERT_EQ(rig.state.sent.size(), 1U);
    EXPECT_EQ(rig.output.status().state, LightState::ready);
    EXPECT_EQ(rig.output.status().devices, std::vector<std::string>{"Lamp"});

    rig.output.set_frame(0, full(7));
    EXPECT_EQ(rig.output.step(1010), 1025);
    EXPECT_EQ(rig.state.sent.size(), 1U);
    rig.output.step(1025);
    ASSERT_EQ(rig.state.sent.size(), 2U);
    EXPECT_EQ(rig.state.sent[1][0], full(7));

    rig.output.set_frame(0, full(7));  // No change.
    EXPECT_EQ(rig.output.step(1100), 1350);
    EXPECT_EQ(rig.output.step(1800), 1825);
    EXPECT_EQ(rig.state.sent.size(), 2U);
    rig.output.step(1825);
    EXPECT_EQ(rig.state.sent.size(), 3U);
    EXPECT_EQ(rig.output.status().frames, 3U);
}

/// A blackout sends the dark frames, keeps the changes, and gives them back at its end.
TEST(LightOutput, Blackout) {
    Rig rig(2);
    DmxFrame head_position{};
    head_position[4] = 128;
    rig.output.set_dark_frame(1, head_position);
    rig.output.set_frame(0, full(9));
    rig.output.set_frame(5, full(9));  // There is no such universe.
    rig.output.set_blackout(true);
    EXPECT_TRUE(rig.output.blackout());
    rig.output.step(0);
    ASSERT_EQ(rig.state.sent.size(), 1U);
    EXPECT_EQ(rig.state.sent[0], (std::vector<DmxFrame>{full(0), head_position}));

    rig.output.set_frame(0, full(10));
    rig.output.step(100);
    EXPECT_EQ(rig.state.sent.size(), 1U) << "A hidden change does not go out.";
    rig.output.set_blackout(false);
    rig.output.step(100);
    ASSERT_EQ(rig.state.sent.size(), 2U);
    EXPECT_EQ(rig.state.sent[1], (std::vector<DmxFrame>{full(10), full(0)}));
}

/// The output opens a port again after a failure, but not immediately, and tells the user why.
TEST(LightOutput, Reconnect) {
    Rig rig;
    rig.state.can_open = false;
    EXPECT_EQ(rig.output.step(0), 2000);
    EXPECT_EQ(rig.output.status().message, "No interface.");
    EXPECT_EQ(rig.output.step(1000), 2000);
    EXPECT_EQ(rig.state.opened, 1);
    rig.state.can_open = true;
    rig.output.step(2000);
    EXPECT_EQ(rig.state.sent.size(), 1U);
    EXPECT_TRUE(rig.output.status().message.empty());

    rig.state.send_fails = true;
    EXPECT_EQ(rig.output.step(3000), 5000);
    EXPECT_FALSE(rig.state.is_open);
    EXPECT_EQ(rig.output.status().state, LightState::searching);
    EXPECT_EQ(rig.output.status().message, "Lost.");
    rig.state.send_fails = false;
    rig.output.step(5000);
    EXPECT_EQ(rig.state.sent.size(), 2U) << "The new device gets the frame with no change.";
}

/// With no device nothing goes out, and a device that comes gets the frame immediately.
TEST(LightOutput, DeviceComes) {
    Rig rig;
    rig.state.has_device = false;
    EXPECT_EQ(rig.output.step(0), 250);
    EXPECT_EQ(rig.output.status().state, LightState::searching);
    EXPECT_EQ(rig.output.status().message, "Connect a lamp.");
    EXPECT_TRUE(rig.state.sent.empty());
    rig.state.has_device = true;
    rig.output.step(250);
    EXPECT_EQ(rig.state.sent.size(), 1U);
}

/// The end closes the port and sends nothing, so the lamps keep their light.
TEST(LightOutput, StopAndStart) {
    Rig rig;
    rig.output.set_frame(0, full(3));
    rig.output.step(0);
    rig.output.stop();
    EXPECT_FALSE(rig.state.is_open);
    EXPECT_EQ(rig.output.status().state, LightState::off);
    EXPECT_EQ(rig.state.sent.size(), 1U);
    rig.output.start();
    rig.output.step(10);
    ASSERT_EQ(rig.state.sent.size(), 2U);
    EXPECT_EQ(rig.state.sent[1][0], full(3));
    EXPECT_EQ(rig.output.status().frames, 1U);
}

/// The thread sends the last change of many fast changes, and not more frames than the port permits.
TEST(LightOutput, Thread) {
    using namespace std::chrono;
    FakeState state;
    LightOutput output(std::make_unique<FakePort>(state));
    const auto begin = steady_clock::now();
    output.start();
    for (int i = 1; i <= 100; ++i) {
        output.set_frame(0, full(static_cast<u8>(i)));
        std::this_thread::sleep_for(milliseconds(2));
    }
    const auto last_is_there = [&] {
        const std::lock_guard lock(state.mutex);
        return !state.sent.empty() && state.sent.back()[0] == full(100);
    };
    while (!last_is_there() && steady_clock::now() - begin < seconds(10)) {
        std::this_thread::sleep_for(milliseconds(1));
    }
    EXPECT_TRUE(last_is_there());
    output.stop();
    const auto time = duration_cast<milliseconds>(steady_clock::now() - begin).count();
    EXPECT_GE(state.count(), 2U);
    // Each frame starts at a full millisecond, so two frames can be 24 ms apart.
    EXPECT_LE(static_cast<s64>(state.count()), time / 24 + 1);
}

}  // namespace
}  // namespace dc::control

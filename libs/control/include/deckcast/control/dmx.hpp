// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The output of light values with DMX512: frames, the devices that take them, and the engine that sends them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace dc::control {

/// The number of channels in one DMX universe.
inline constexpr usize dmx_channels = 512;

/// The values of one universe. The DMX channel 1 is the first value.
using DmxFrame = std::array<u8, dmx_channels>;

/// What a LightPort found.
struct LightDevices {
    std::vector<std::string> names;  ///< The devices that get the light values. Empty when there is none.
    std::string hint;                ///< With no device: what the user can do, or empty.
};

/// A way to send DMX frames, for example a USB interface or a network protocol. LightOutput calls all the functions
/// except the constructor and the destructor from one thread.
class LightPort {
public:
    /// Closes the port.
    virtual ~LightPort() = default;

    /// Gives the name of the type of port for the user, for example "Art-Net".
    [[nodiscard]] virtual std::string name() const = 0;

    /// Opens the port for a number of universes. It can wait for the answer of a device.
    [[nodiscard]] virtual Result<void> open(usize universes) = 0;

    /// Does the regular work, for example the search for devices, and updates devices(). now_ms is a time that only
    /// goes up. A failure means that the port must be opened again.
    [[nodiscard]] virtual Result<void> poll(s64 now_ms) = 0;

    /// Sends one frame for each universe of open(). A failure means that the port must be opened again.
    [[nodiscard]] virtual Result<void> send(std::span<const DmxFrame> universes) = 0;

    /// Closes the port. It sends nothing, so the lamps keep their light.
    virtual void close() noexcept = 0;

    /// Gives the devices that the last poll() found.
    [[nodiscard]] const LightDevices& devices() const noexcept { return devices_; }

protected:
    LightDevices devices_;  ///< The port updates it in poll() and clears it in close().
};

/// The times of a LightOutput. The default values agree with the USB interfaces and with Art-Net.
struct LightOutputOptions {
    usize universes{1};   ///< The number of universes, 1 or more.
    s64 frame_ms{25};     ///< The shortest time between two frames: 40 frames each second.
    s64 repeat_ms{800};   ///< The time after which a frame with no change goes out again.
    s64 retry_ms{2000};   ///< The time between two tries to open the port.
    bool threaded{true};  ///< Use a thread. The tests set it to false and call step().
};

/// The state of a LightOutput.
enum class LightState {
    off,        ///< The output is stopped. A different program can control the lamps.
    searching,  ///< No device is there. The output tries again.
    ready,      ///< The light values go out.
};

/// What a LightOutput does now.
struct LightStatus {
    LightState state{LightState::off};  ///< The state.
    std::vector<std::string> devices;   ///< The devices that get the light values.
    std::string message;                ///< While it searches: what is wrong, or what the user can do.
    u64 frames{0};                      ///< The number of frames that went out since start().
};

/// Sends DMX frames to a port on a thread of its own. It sends a change immediately, but not more often than the port
/// permits, and it repeats a frame with no change. It opens a lost device again. All the functions except step() can be
/// called from all threads except the audio thread, but call start(), stop() and the destructor from one thread.
class LightOutput {
public:
    /// Makes a stopped output for a port. All the channels are 0.
    explicit LightOutput(std::unique_ptr<LightPort> port, LightOutputOptions options = {});
    /// Stops the output.
    ~LightOutput();
    LightOutput(const LightOutput&) = delete;
    LightOutput& operator=(const LightOutput&) = delete;

    /// Starts to send. The program that starts the output controls the lamps.
    void start();
    /// Stops and closes the port. The lamps keep their light, so a different program can take them with no dark moment.
    void stop();

    /// Sets the values of a universe. The first universe is 0. It does nothing for a universe that does not exist.
    void set_frame(usize universe, const DmxFrame& frame);
    /// Sets the values that a universe sends during a blackout. They are 0 at first. Give the moving heads their
    /// position here, or they turn to position 0 in the dark.
    void set_dark_frame(usize universe, const DmxFrame& frame);
    /// Starts or ends a blackout. The values of set_frame() come back at its end.
    void set_blackout(bool on);
    /// Tells if there is a blackout.
    [[nodiscard]] bool blackout() const;

    /// Gives the number of universes.
    [[nodiscard]] usize universes() const noexcept { return options_.universes; }
    /// Gives the name of the type of port.
    [[nodiscard]] std::string port_name() const { return port_->name(); }
    /// Tells what the output does now.
    [[nodiscard]] LightStatus status() const;

    /// Does the work for the time now_ms and gives the time of the next step. The thread calls it. A test calls it
    /// when the output has no thread. A change can need a step before that time.
    s64 step(s64 now_ms);

private:
    /// Replaces a frame, and wakes the thread when the output shows this set of frames.
    void store(std::vector<DmxFrame>& frames, usize universe, const DmxFrame& frame, bool shown);
    /// Marks a change and wakes the thread. The caller holds the mutex.
    void change();
    /// Closes the port after a failure, and gives the time of the next try.
    s64 fail_port(const Error& error, s64 now_ms);
    /// Runs the steps until stop().
    void run();

    const std::unique_ptr<LightPort> port_;
    const LightOutputOptions options_;

    // Only step() uses these, and start() and stop() while no thread runs.
    bool open_{false};               // The port is open.
    s64 retry_at_{0};                // The time of the next try to open the port.
    s64 sent_at_{0};                 // The time of the last frame.
    bool sent_{false};               // A frame went out since a device came.
    std::vector<DmxFrame> sending_;  // The copy of the frames that goes out.

    mutable std::mutex mutex_;      // Guards all the members below.
    std::condition_variable wake_;  // Wakes the thread after a change.
    std::vector<DmxFrame> frames_;  // The frames of set_frame().
    std::vector<DmxFrame> dark_;    // The frames of set_dark_frame().
    bool blackout_{false};          // The dark frames go out.
    bool changed_{true};            // The frames are different from the last ones that went out.
    bool woken_{false};             // A change came since the last step started.
    bool running_{false};           // start() was called.
    LightStatus status_;            // What status() gives.
    std::thread thread_;            // Only start() and stop() use it.
};

}  // namespace dc::control

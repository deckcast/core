// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The controller hub: it finds the controllers that are connected, opens them with their presets,
/// collects their events and sends the states of the application to their lights.

#include <deckcast/base/result.hpp>
#include <deckcast/control/device.hpp>
#include <deckcast/control/learn.hpp>
#include <deckcast/control/mapper.hpp>
#include <deckcast/control/preset.hpp>

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// An event of a controller, for the application.
struct HubEvent {
    std::string device;                ///< The identifier of the input port of the controller.
    std::string action;                ///< The action name.
    int target{-1};                    ///< The deck, channel or slot, or -1.
    EventKind kind{EventKind::value};  ///< The kind of event.
    double value{0.0};                 ///< The value, as the kind tells.
    std::string layer;                 ///< The layer of the binding. Empty is the base layer.
};

/// A controller that the hub has open.
struct HubDevice {
    std::string id;          ///< The identifier of the input port.
    std::string name;        ///< The device name, without the direction words of the port.
    std::string preset;      ///< The name of the preset, or empty text when the device has no preset.
    bool has_output{false};  ///< The device has an output for its lights.
};

/// A change that scan() found.
struct HubChange {
    bool added{true};  ///< True when the device was opened, false when it was closed.
    HubDevice device;  ///< The device.
};

/// A control that the hub learned.
struct HubLearned {
    std::string device;      ///< The identifier of the input port.
    LearnedControl control;  ///< The control and its encoding.
};

/// The settings of a hub.
struct HubOptions {
    bool open_unmatched{false};    ///< Also open controllers with no preset, for MIDI learn.
    std::size_t max_events{4096};  ///< The events that the hub keeps before the oldest are dropped.
};

/// Finds and opens controllers, and connects them to the application. All functions are thread
/// safe. The back end calls the hub on its own threads.
class ControllerHub {
public:
    /// Makes a hub. Gives the error of validate_preset() for a preset that is not valid.
    [[nodiscard]] static Result<std::unique_ptr<ControllerHub>> make(std::unique_ptr<MidiBackend> backend,
                                                                     std::vector<Preset> presets,
                                                                     HubOptions options = {});

    /// Closes all devices.
    ~ControllerHub();

    /// A hub cannot be copied.
    ControllerHub(const ControllerHub&) = delete;
    /// A hub cannot be copied.
    ControllerHub& operator=(const ControllerHub&) = delete;

    /// Looks for added and removed controllers. Call it from time to time, for example every 2
    /// seconds. An added controller is opened with the preset of its device name; then its
    /// lights get their last values. A removed or failed controller is closed. Ports of the system
    /// (see is_system_port()) are not opened.
    [[nodiscard]] Result<std::vector<HubChange>> scan();

    /// Gives the open controllers.
    [[nodiscard]] std::vector<HubDevice> devices() const;

    /// Moves the events that came since the last call to out. Gives the number of events.
    std::size_t take_events(std::vector<HubEvent>& out);

    /// Gives the number of events that were dropped because the application did not take them.
    [[nodiscard]] std::uint64_t dropped_events() const;

    /// Sends the value of a state, 0 to 1, to the lights of all controllers. The hub keeps the
    /// value for controllers that are connected later.
    void feedback(std::string_view action, int target, double value);

    /// Tells all mappers the value of an action, 0 to 1, for the soft takeover. The hub keeps the
    /// value for controllers that are connected later.
    void set_value(std::string_view action, int target, double value);

    /// Changes the preset of an open controller, for example after MIDI learn. Gives not_found
    /// for a device that is not open, and the error of validate_preset() for a preset that is not
    /// valid.
    [[nodiscard]] Result<void> set_preset(std::string_view device, Preset preset);

    /// Starts MIDI learn. While it runs, the controllers give no events.
    void start_learn();

    /// Gives the learned control when the learner is sure. MIDI learn continues.
    [[nodiscard]] std::optional<HubLearned> learn_result() const;

    /// Stops MIDI learn and gives the best guess, or no value when no control moved.
    std::optional<HubLearned> finish_learn();

private:
    struct Device;

    /// Makes a hub. Use make().
    ControllerHub(std::unique_ptr<MidiBackend> backend, std::vector<Preset> presets, HubOptions options);

    /// Reads bytes of a device. The back end calls it on its thread.
    void receive(Device& device, std::span<const std::uint8_t> bytes);

    /// Sends messages to the output of a device. The mutex must be locked.
    static void send_messages(Device& device, const std::vector<MidiMessage>& messages);

    /// Gives a new mapper the states and values that the application gave, and sends all its
    /// lights. The mutex must be locked.
    void prepare_mapper(Device& device);

    std::unique_ptr<MidiBackend> backend_;
    std::vector<Preset> presets_;
    HubOptions options_;
    std::mutex scan_mutex_;  ///< Only one scan runs at a time.
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Device>> devices_;
    std::vector<HubEvent> events_;
    std::map<std::pair<std::string, int>, double> states_;  ///< The last state of each light action.
    std::map<std::pair<std::string, int>, double> values_;  ///< The last value of each action.
    std::uint64_t dropped_{0};
    bool learning_{false};
    std::string learn_device_;
    ControlLearner learner_;
};

}  // namespace dc::control

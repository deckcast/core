// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The mapper: it changes MIDI messages into the events of the actions of a preset, and the states
/// of the application into the MIDI messages of the lights.

#include <deckcast/base/result.hpp>
#include <deckcast/control/midi.hpp>
#include <deckcast/control/preset.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The kinds of event that the mapper gives.
enum class EventKind : std::uint8_t {
    press,    ///< A momentary button was pressed. The value is the velocity, 0 to 1.
    release,  ///< A momentary button was released. The value is 0.
    value,    ///< An absolute control, or a toggle button, has a new value, 0 to 1.
    delta,    ///< An encoder turned. The value is the number of steps times the sensitivity.
};

/// One event for the application.
struct ControlEvent {
    std::string_view action;           ///< The action name. It points into the preset of the mapper.
    int target{-1};                    ///< The deck, channel or slot, or -1.
    EventKind kind{EventKind::value};  ///< The kind of event.
    double value{0.0};                 ///< The value, as the kind tells.
    std::string_view layer;            ///< The layer of the binding. Empty is the base layer.
};

/// Changes MIDI messages into events, with the layers, the soft takeover, the 14-bit controls and
/// NRPN of a preset. One mapper is for one controller. It is not thread safe: use it from one
/// thread, for example the thread that reads the MIDI input.
class ControlMapper {
public:
    /// Makes a mapper for a preset. Gives the error of validate_preset() for a preset that is
    /// not valid.
    [[nodiscard]] static Result<ControlMapper> make(Preset preset);

    /// Reads one message, and adds its events to events. Gives the number of events that were
    /// added. Messages for no binding give no event.
    std::size_t process(const MidiMessage& message, std::vector<ControlEvent>& events);

    /// Tells the mapper the value of an action in the application, 0 to 1. The soft takeover of
    /// the absolute controls of the action uses it: when the value changes by more than the
    /// threshold from the last value of the control, the control waits until it reaches the value.
    void set_value(std::string_view action, int target, double value);

    /// Sets the soft takeover threshold, 0 to 1. The default is 3/127.
    void set_takeover_threshold(double threshold) noexcept;

    /// Gives the MIDI messages that set the lights of a state to a value, 0 to 1. A light that has
    /// the same value as before gives no message.
    void feedback(std::string_view action, int target, double value, std::vector<MidiMessage>& out);

    /// Gives the MIDI messages that set every light to its last value, for example after the
    /// device was connected again. A light with no value yet gets its off value.
    void refresh(std::vector<MidiMessage>& out) const;

    /// Gives the active layers, the most recent first.
    [[nodiscard]] const std::vector<std::string>& active_layers() const noexcept { return layers_; }

    /// Releases all modifiers and the toggle states of the layers.
    void clear_layers() noexcept;

    /// Gives the preset of the mapper.
    [[nodiscard]] const Preset& preset() const noexcept { return preset_; }

private:
    /// The state of one binding.
    struct BindingState {
        double last{-1.0};    ///< The last value of an absolute control, or -1.
        double app{-1.0};     ///< The value of the application, or -1 when it is not known.
        bool caught{true};    ///< Soft takeover: the control is at the value of the application.
        bool toggled{false};  ///< The state of a toggle button.
        bool held{false};     ///< A momentary button is down.
    };

    /// The NRPN state of one channel.
    struct NrpnState {
        int param_msb{-1};
        int param_lsb{-1};
        int data_msb{-1};
    };

    /// Makes a mapper. Use make().
    explicit ControlMapper(Preset preset);

    /// Gives the binding for a control in the active layers, or -1.
    [[nodiscard]] int find_binding(const ControlId& control) const noexcept;

    /// Handles a modifier message. Tells if the message was for a modifier.
    bool handle_modifier(ControlKind kind, std::uint8_t channel, std::uint16_t number, bool pressed);

    /// Gives the event of an absolute value of a binding, with the soft takeover.
    std::size_t emit_absolute(int index, double value, std::vector<ControlEvent>& events);

    /// Gives the event of a button press or release of a binding.
    std::size_t emit_button(int index, bool pressed, double velocity, std::vector<ControlEvent>& events);

    /// Gives the event of an encoder delta of a binding.
    std::size_t emit_delta(int index, double steps, std::vector<ControlEvent>& events);

    /// Handles a control change.
    std::size_t handle_cc(std::uint8_t channel, std::uint8_t number, std::uint8_t value,
                          std::vector<ControlEvent>& events);

    Preset preset_;
    std::vector<BindingState> states_;
    std::vector<int> light_values_;       ///< The last value sent to each light, or -1.
    std::vector<std::string> layers_;     ///< The active layers, the most recent first.
    std::vector<bool> modifier_toggled_;  ///< The toggle state of each modifier.
    std::array<NrpnState, 16> nrpn_{};
    std::array<std::array<std::uint8_t, 32>, 16> cc_msb_{};  ///< The last MSB of each 14-bit CC.
    std::array<bool, 16> nrpn_channel_{};                    ///< A channel has NRPN bindings.
    double threshold_{3.0 / 127.0};
};

}  // namespace dc::control

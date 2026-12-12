// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The mapper: it changes MIDI messages and HID input reports into the events of the actions of a
/// preset, and the states of the application into the MIDI messages or HID output reports of the
/// lights.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/control/hid.hpp>
#include <deckcast/control/midi.hpp>
#include <deckcast/control/preset.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The kinds of event that the mapper gives.
enum class EventKind : u8 {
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
    f64 value{0.0};                    ///< The value, as the kind tells.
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
    usize process(const MidiMessage& message, std::vector<ControlEvent>& events);

    /// Reads one HID input report, and adds the events of its fields to events. Gives the number of
    /// events that were added. The first report of a field only sets its start value. Then a
    /// button, an absolute control or a counter gives an event when its field changes; a relative
    /// field gives an event for each report that is not 0.
    usize process_report(u8 report_id, std::span<const u8> data, std::vector<ControlEvent>& events);

    /// Tells the mapper the value of an action in the application, 0 to 1. The soft takeover of
    /// the absolute controls of the action uses it: when the value changes by more than the
    /// threshold from the last value of the control, the control waits until it reaches the value.
    void set_value(std::string_view action, int target, f64 value);

    /// Sets the soft takeover threshold, 0 to 1. The default is 3/127.
    void set_takeover_threshold(f64 threshold) noexcept;

    /// Gives the MIDI messages that set the lights of a state to a value, 0 to 1. A light that has
    /// the same value as before gives no message.
    void feedback(std::string_view action, int target, f64 value, std::vector<MidiMessage>& out);

    /// Gives the MIDI messages that set every light to its last value, for example after the
    /// device was connected again. A light with no value yet gets its off value.
    void refresh(std::vector<MidiMessage>& out) const;

    /// Gives the HID output reports that feedback() changed since the last call.
    void take_reports(std::vector<HidReport>& out);

    /// Gives all HID output reports, with every HID light at its last value or its off value.
    void refresh_reports(std::vector<HidReport>& out);

    /// Gives the active layers, the most recent first.
    [[nodiscard]] const std::vector<std::string>& active_layers() const noexcept { return layers_; }

    /// Releases all modifiers and the toggle states of the layers.
    void clear_layers() noexcept;

    /// Gives the preset of the mapper.
    [[nodiscard]] const Preset& preset() const noexcept { return preset_; }

private:
    /// The state of one binding.
    struct BindingState {
        f64 last{-1.0};       ///< The last value of an absolute control, or -1.
        f64 app{-1.0};        ///< The value of the application, or -1 when it is not known.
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

    /// The last value of one HID input field.
    struct HidInput {
        ControlId control;  ///< The field.
        u32 last{0};        ///< The last value.
        bool seen{false};   ///< A report with the field came.
    };

    /// The bytes of one HID output report.
    struct HidOutput {
        u8 id{0};              ///< The report ID.
        std::vector<u8> data;  ///< The report data.
        bool dirty{false};     ///< A light changed since the report was last given.
    };

    /// Handles a modifier control. Tells if the control is a modifier.
    bool handle_modifier(const ControlId& control, bool pressed);

    /// Writes the value of a HID light into its output report.
    void write_hid_light(usize light, int value);

    /// Gives the events of one HID field that has a new value.
    usize handle_hid(HidInput& input, u32 value, bool first, std::vector<ControlEvent>& events);

    /// Gives the event of an absolute value of a binding, with the soft takeover.
    usize emit_absolute(int index, f64 value, std::vector<ControlEvent>& events);

    /// Gives the event of a button press or release of a binding.
    usize emit_button(int index, bool pressed, f64 velocity, std::vector<ControlEvent>& events);

    /// Gives the event of an encoder delta of a binding.
    usize emit_delta(int index, f64 steps, std::vector<ControlEvent>& events);

    /// Handles a control change.
    usize handle_cc(u8 channel, u8 number, u8 value, std::vector<ControlEvent>& events);

    Preset preset_;
    std::vector<BindingState> states_;
    std::vector<int> light_values_;       ///< The last value sent to each light, or -1.
    std::vector<std::string> layers_;     ///< The active layers, the most recent first.
    std::vector<bool> modifier_toggled_;  ///< The toggle state of each modifier.
    std::array<NrpnState, 16> nrpn_{};
    std::array<std::array<u8, 32>, 16> cc_msb_{};  ///< The last MSB of each 14-bit CC.
    std::array<bool, 16> nrpn_channel_{};          ///< A channel has NRPN bindings.
    std::vector<HidInput> hid_inputs_;             ///< The HID fields of the bindings and modifiers.
    std::vector<HidOutput> hid_outputs_;           ///< The HID output reports of the lights.
    f64 threshold_{3.0 / 127.0};
};

}  // namespace dc::control

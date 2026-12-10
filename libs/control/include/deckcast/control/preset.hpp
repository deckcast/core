// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Mapping presets: which control of a MIDI controller does which action of the application,
/// which light shows which state, and the JSON file format of a preset.

#include <deckcast/base/result.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::control {

/// The kinds of physical control that a preset can name.
enum class ControlKind : std::uint8_t {
    note,              ///< A note: a button or a pad.
    cc,                ///< A 7-bit control change.
    cc14,              ///< A 14-bit control change: MSB on controller n (0 to 31), LSB on n + 32.
    pitch_bend,        ///< The 14-bit pitch bend of a channel.
    nrpn,              ///< A non-registered parameter number (CC 99, 98, 6, 38, 96 and 97).
    channel_pressure,  ///< The 7-bit channel pressure.
};

/// One physical control: its kind, channel and number.
struct ControlId {
    ControlKind kind{ControlKind::note};  ///< The kind of control.
    std::uint8_t channel{0};              ///< The channel, 0 to 15 (channel 1 is 0).
    std::uint16_t number{0};  ///< The key or controller number. 0 to 16383 for NRPN. 0 for pitch bend and pressure.

    /// Compares two controls.
    friend constexpr bool operator==(const ControlId&, const ControlId&) = default;
};

/// How the values of a control become events.
enum class Encoding : std::uint8_t {
    absolute,         ///< A position: a fader or a knob. The value is 0 to 1.
    button,           ///< Press and release. A note on with a velocity, or a CC of 64 or more, is a press.
    relative_twos,    ///< An encoder: 1 to 63 is +1 to +63, 127 to 65 is -1 to -63 (two's complement).
    relative_offset,  ///< An encoder: 65 to 127 is +1 to +63, 63 to 1 is -1 to -63 (binary offset).
    relative_sign,    ///< An encoder: 1 to 63 is +1 to +63, 65 to 127 is -1 to -63 (sign and magnitude).
};

/// What a button does.
enum class ButtonMode : std::uint8_t {
    momentary,  ///< A press event and a release event.
    toggle,     ///< Each press changes the state between 0 and 1. The release does nothing.
};

/// Connects one control to one action of the application.
struct Binding {
    std::string action;  ///< The action name of the application, for example "deck.play".
    int target{-1};      ///< The deck, channel or slot of the action, or -1 when the action has none.
    ControlId control;   ///< The physical control.
    Encoding encoding{Encoding::absolute};   ///< How the values become events.
    ButtonMode mode{ButtonMode::momentary};  ///< For a button: momentary or toggle.
    std::string layer;                       ///< The layer of the binding. Empty is the base layer.
    bool invert{false};                      ///< Gives 1 - value, or the negative delta.
    bool soft_takeover{false};               ///< An absolute control waits until it reaches the value.
    double sensitivity{1.0};                 ///< The factor of the delta of an encoder.
};

/// A control that selects a layer, for example a shift button.
struct Modifier {
    std::string layer;                       ///< The layer that the control selects.
    ControlId control;                       ///< The physical control: a note or a CC button.
    ButtonMode mode{ButtonMode::momentary};  ///< Momentary: active while it is held. Toggle: each press.
};

/// A light, or another output of the controller, that shows a state of the application.
struct Light {
    std::string action;    ///< The state name of the application, for example "deck.play".
    int target{-1};        ///< The deck, channel or slot, or -1.
    ControlId control;     ///< The note or 7-bit CC that sets the light.
    std::uint8_t on{127};  ///< The value for a state of 1, or the top of the scale.
    std::uint8_t off{0};   ///< The value for a state of 0, or the bottom of the scale.
    bool scaled{false};    ///< Sends a value between off and on, for a meter. Else on at 0.5 and more.
};

/// A mapping preset for one controller.
struct Preset {
    std::string name;                 ///< The name for people.
    std::string device;               ///< The device name to match, without case. Empty matches no device.
    std::vector<Modifier> modifiers;  ///< The controls that select layers.
    std::vector<Binding> bindings;    ///< The controls and their actions.
    std::vector<Light> lights;        ///< The lights and their states.
};

/// The format number of the preset JSON that this version writes and reads.
inline constexpr int preset_format = 1;

/// Checks a preset. Gives invalid_argument for a value out of its range, an encoding that the
/// kind of control cannot give, or a light that is not a note or a 7-bit CC. Gives conflict for two
/// bindings of the same control in the same layer, or a modifier control that a binding also uses.
[[nodiscard]] Result<void> validate_preset(const Preset& preset);

/// Reads the JSON text of a preset and checks it with validate_preset(). Channels are 1 to 16 in
/// the JSON. Gives parse for text that is not JSON or a field with the wrong type, and
/// unsupported for a newer format.
[[nodiscard]] Result<Preset> parse_preset(std::string_view json);

/// Gives the JSON text of a preset, with all fields.
[[nodiscard]] std::string preset_json(const Preset& preset);

/// Tells if a preset is for a device: its device text is part of the device name, without case.
[[nodiscard]] bool preset_matches(const Preset& preset, std::string_view device_name) noexcept;

/// Gives the index of the preset for a device: the match with the longest device text. Gives -1
/// when no preset matches.
[[nodiscard]] int choose_preset(std::span<const Preset> presets, std::string_view device_name) noexcept;

/// Gives the name of a control kind as in the JSON: "note", "cc", "cc14", "pitch_bend", "nrpn" or
/// "channel_pressure".
[[nodiscard]] const char* to_string(ControlKind kind) noexcept;

/// Gives the name of an encoding as in the JSON: "absolute", "button", "relative_twos",
/// "relative_offset" or "relative_sign".
[[nodiscard]] const char* to_string(Encoding encoding) noexcept;

}  // namespace dc::control

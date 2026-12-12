// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/mapper.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

namespace dc::control {

namespace {

constexpr f64 max7 = 127.0;
constexpr f64 max14 = 16383.0;

/// Gives the steps of a 7-bit encoder value.
int relative_steps(Encoding encoding, u8 value) noexcept {
    const int v = value & 0x7F;
    switch (encoding) {
        case Encoding::relative_twos: return v < 64 ? v : v - 128;
        case Encoding::relative_offset: return v - 64;
        case Encoding::relative_sign: return v < 64 ? v : -(v - 64);
        default: return 0;
    }
}

/// Tells if a relative encoding.
bool is_relative(Encoding encoding) noexcept {
    return encoding == Encoding::relative_twos || encoding == Encoding::relative_offset ||
           encoding == Encoding::relative_sign;
}

}  // namespace

/// Makes the states of the bindings, lights and modifiers of a preset.
ControlMapper::ControlMapper(Preset preset) : preset_(std::move(preset)) {
    states_.resize(preset_.bindings.size());
    light_values_.assign(preset_.lights.size(), -1);
    modifier_toggled_.assign(preset_.modifiers.size(), false);
    /// Adds a HID field to the inputs once.
    const auto add_hid = [this](const ControlId& c) {
        if (c.kind == ControlKind::hid &&
            std::none_of(hid_inputs_.begin(), hid_inputs_.end(), [&](const HidInput& h) { return h.control == c; })) {
            hid_inputs_.push_back({c, 0, false});
        }
    };
    for (const auto& b : preset_.bindings) {
        if (b.control.kind == ControlKind::nrpn) {
            nrpn_channel_[b.control.channel] = true;
        }
        add_hid(b.control);
    }
    for (const auto& m : preset_.modifiers) {
        add_hid(m.control);
    }
    for (const auto& r : preset_.output_reports) {
        hid_outputs_.push_back({r.id, std::vector<u8>(r.size, 0), false});
    }
}

/// Checks a preset and makes a mapper for it.
Result<ControlMapper> ControlMapper::make(Preset preset) {
    if (auto ok = validate_preset(preset); !ok) {
        return ok.error();
    }
    return ControlMapper(std::move(preset));
}

/// Sets the soft takeover threshold, limited to 0 to 1.
void ControlMapper::set_takeover_threshold(f64 threshold) noexcept {
    threshold_ = std::clamp(threshold, 0.0, 1.0);
}

/// Releases all modifiers and the toggle states of the layers.
void ControlMapper::clear_layers() noexcept {
    layers_.clear();
    std::fill(modifier_toggled_.begin(), modifier_toggled_.end(), false);
}

/// Gives the binding of a control in the active layers, then in the base layer, or -1.
int ControlMapper::find_binding(const ControlId& control) const noexcept {
    /// Gives the binding of the control in one layer, or -1.
    const auto find_in = [&](std::string_view layer) {
        for (usize i = 0; i < preset_.bindings.size(); ++i) {
            const auto& b = preset_.bindings[i];
            if (b.layer == layer && b.control == control) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    for (const auto& layer : layers_) {
        if (const int i = find_in(layer); i >= 0) {
            return i;
        }
    }
    return find_in({});
}

/// Updates the active layers for a modifier control. Tells if the control is a modifier.
bool ControlMapper::handle_modifier(const ControlId& control, bool pressed) {
    for (usize i = 0; i < preset_.modifiers.size(); ++i) {
        const auto& m = preset_.modifiers[i];
        if (!(m.control == control)) {
            continue;
        }
        const auto it = std::find(layers_.begin(), layers_.end(), m.layer);
        if (m.mode == ButtonMode::toggle) {
            if (pressed) {
                modifier_toggled_[i] = !modifier_toggled_[i];
                if (it != layers_.end()) {
                    layers_.erase(it);
                }
                if (modifier_toggled_[i]) {
                    layers_.insert(layers_.begin(), m.layer);
                }
            }
        } else if (pressed) {
            if (it != layers_.end()) {
                layers_.erase(it);
            }
            layers_.insert(layers_.begin(), m.layer);
        } else if (it != layers_.end()) {
            layers_.erase(it);
        }
        return true;
    }
    return false;
}

/// Adds the event of an absolute value, after the invert and the soft takeover.
usize ControlMapper::emit_absolute(int index, f64 value, std::vector<ControlEvent>& events) {
    const auto& b = preset_.bindings[static_cast<usize>(index)];
    auto& s = states_[static_cast<usize>(index)];
    value = std::clamp(value, 0.0, 1.0);
    if (b.invert) {
        value = 1.0 - value;
    }
    if (b.soft_takeover && !s.caught && s.app >= 0.0) {
        const bool near = std::abs(value - s.app) <= threshold_;
        const bool crossed = s.last >= 0.0 && (s.last - s.app) * (value - s.app) <= 0.0;
        if (!near && !crossed) {
            s.last = value;
            return 0;
        }
        s.caught = true;
    }
    s.last = value;
    s.app = value;
    events.push_back({b.action, b.target, EventKind::value, value, b.layer});
    return 1;
}

/// Adds the event of a button press or release.
usize ControlMapper::emit_button(int index, bool pressed, f64 velocity, std::vector<ControlEvent>& events) {
    const auto& b = preset_.bindings[static_cast<usize>(index)];
    auto& s = states_[static_cast<usize>(index)];
    if (b.encoding == Encoding::absolute) {
        return emit_absolute(index, pressed ? velocity : 0.0, events);
    }
    if (b.mode == ButtonMode::toggle) {
        if (!pressed) {
            return 0;
        }
        s.toggled = !s.toggled;
        events.push_back({b.action, b.target, EventKind::value, s.toggled ? 1.0 : 0.0, b.layer});
        return 1;
    }
    if (pressed == s.held) {
        return 0;  // A second press with no release between.
    }
    s.held = pressed;
    events.push_back(
        {b.action, b.target, pressed ? EventKind::press : EventKind::release, pressed ? velocity : 0.0, b.layer});
    return 1;
}

/// Adds the event of an encoder delta, with the sensitivity and the invert.
usize ControlMapper::emit_delta(int index, f64 steps, std::vector<ControlEvent>& events) {
    const auto& b = preset_.bindings[static_cast<usize>(index)];
    if (steps == 0.0) {
        return 0;
    }
    const f64 delta = steps * b.sensitivity * (b.invert ? -1.0 : 1.0);
    events.push_back({b.action, b.target, EventKind::delta, delta, b.layer});
    return 1;
}

/// Handles a control change: 14-bit controls, NRPN, modifiers and 7-bit bindings.
usize ControlMapper::handle_cc(u8 channel, u8 number, u8 value, std::vector<ControlEvent>& events) {
    // A 14-bit control: the MSB sets the value with an LSB of 0, the LSB then makes it exact.
    if (number < 32) {
        const int index = find_binding({ControlKind::cc14, channel, number});
        if (index >= 0) {
            cc_msb_[channel][number] = value;
            return emit_absolute(index, static_cast<f64>(value << 7U) / max14, events);
        }
    } else if (number < 64) {
        const auto msb_number = static_cast<u8>(number - 32);
        const int index = find_binding({ControlKind::cc14, channel, msb_number});
        if (index >= 0) {
            const auto msb = cc_msb_[channel][msb_number];
            return emit_absolute(index, static_cast<f64>((msb << 7U) | value) / max14, events);
        }
    }
    if (nrpn_channel_[channel]) {
        auto& n = nrpn_[channel];
        /// Gives the selected parameter number, or -1.
        const auto param = [&n]() -> int {
            if (n.param_msb < 0 || n.param_lsb < 0 || (n.param_msb == 127 && n.param_lsb == 127)) {
                return -1;
            }
            return (n.param_msb << 7) | n.param_lsb;
        };
        switch (number) {
            case 99:
                n.param_msb = value;
                n.data_msb = -1;
                return 0;
            case 98:
                n.param_lsb = value;
                n.data_msb = -1;
                return 0;
            case 101:
            case 100:
                // A registered parameter number ends the NRPN.
                n = NrpnState{};
                return 0;
            case 6:
            case 38:
            case 96:
            case 97: {
                const int p = param();
                if (p < 0) {
                    return 0;
                }
                const int index = find_binding({ControlKind::nrpn, channel, static_cast<u16>(p)});
                if (index < 0) {
                    return 0;
                }
                const auto encoding = preset_.bindings[static_cast<usize>(index)].encoding;
                if (number == 96 || number == 97) {
                    return is_relative(encoding) ? emit_delta(index, number == 96 ? 1.0 : -1.0, events) : 0;
                }
                if (is_relative(encoding)) {
                    return number == 6 ? emit_delta(index, relative_steps(encoding, value), events) : 0;
                }
                if (number == 6) {
                    n.data_msb = value;
                    return emit_absolute(index, static_cast<f64>(value << 7U) / max14, events);
                }
                if (n.data_msb < 0) {
                    return 0;
                }
                return emit_absolute(index, static_cast<f64>((n.data_msb << 7) | value) / max14, events);
            }
            default: break;
        }
    }
    if (handle_modifier({ControlKind::cc, channel, number}, value >= 64)) {
        return 0;
    }
    const int index = find_binding({ControlKind::cc, channel, number});
    if (index < 0) {
        return 0;
    }
    const auto encoding = preset_.bindings[static_cast<usize>(index)].encoding;
    if (encoding == Encoding::button) {
        return emit_button(index, value >= 64, static_cast<f64>(value) / max7, events);
    }
    if (is_relative(encoding)) {
        return emit_delta(index, relative_steps(encoding, value), events);
    }
    return emit_absolute(index, static_cast<f64>(value) / max7, events);
}

/// Reads one message and adds its events.
usize ControlMapper::process(const MidiMessage& message, std::vector<ControlEvent>& events) {
    const auto channel = static_cast<u8>(message.channel & 0x0FU);
    switch (message.type) {
        case MessageType::note_on:
        case MessageType::note_off: {
            const bool pressed = message.type == MessageType::note_on && message.data2 > 0;
            if (handle_modifier({ControlKind::note, channel, message.data1}, pressed)) {
                return 0;
            }
            const int index = find_binding({ControlKind::note, channel, message.data1});
            if (index < 0) {
                return 0;
            }
            return emit_button(index, pressed, static_cast<f64>(message.data2) / max7, events);
        }
        case MessageType::control_change:
            return handle_cc(channel, static_cast<u8>(message.data1 & 0x7FU), static_cast<u8>(message.data2 & 0x7FU),
                             events);
        case MessageType::pitch_bend: {
            const int index = find_binding({ControlKind::pitch_bend, channel, 0});
            return index < 0 ? 0 : emit_absolute(index, static_cast<f64>(message.value14()) / max14, events);
        }
        case MessageType::channel_pressure: {
            const int index = find_binding({ControlKind::channel_pressure, channel, 0});
            return index < 0 ? 0 : emit_absolute(index, static_cast<f64>(message.data1) / max7, events);
        }
        default: return 0;
    }
}

/// Gives the events of one HID field. The first value of a field only sets its start value, except
/// for a relative field, whose value is already a change.
usize ControlMapper::handle_hid(HidInput& input, u32 value, bool first, std::vector<ControlEvent>& events) {
    const ControlId& c = input.control;
    const u32 previous = input.last;
    input.last = value;
    input.seen = true;
    const bool changed = !first && value != previous;
    if (changed && handle_modifier(c, value != 0)) {
        return 0;
    }
    const int index = find_binding(c);
    if (index < 0) {
        return 0;
    }
    const auto& b = preset_.bindings[static_cast<usize>(index)];
    const f64 top = c.size >= 32 ? 4294967295.0 : static_cast<f64>((u64{1} << c.size) - 1U);
    switch (b.encoding) {
        case Encoding::relative_twos: return value == 0 ? 0 : emit_delta(index, hid_signed(value, c.size), events);
        case Encoding::counter: return changed ? emit_delta(index, hid_signed(value - previous, c.size), events) : 0;
        case Encoding::button: return changed ? emit_button(index, value != 0, 1.0, events) : 0;
        case Encoding::absolute:
            if (first) {
                const f64 v = static_cast<f64>(value) / top;
                states_[static_cast<usize>(index)].last = b.invert ? 1.0 - v : v;
                return 0;
            }
            return changed ? emit_absolute(index, static_cast<f64>(value) / top, events) : 0;
        default: return 0;
    }
}

/// Reads the fields of one HID input report. A field after the end of the report is not read.
usize ControlMapper::process_report(u8 report_id, std::span<const u8> data, std::vector<ControlEvent>& events) {
    usize added = 0;
    for (auto& input : hid_inputs_) {
        const ControlId& c = input.control;
        if (c.channel != report_id || static_cast<usize>(c.number) * 8U + c.bit + c.size > data.size() * 8U) {
            continue;
        }
        added += handle_hid(input, hid_field(data, c.number, c.bit, c.size), !input.seen, events);
    }
    return added;
}

/// Writes the value of a HID light into its output report, and marks the report as changed.
void ControlMapper::write_hid_light(usize light, int value) {
    const auto& l = preset_.lights[light];
    for (auto& out : hid_outputs_) {
        if (out.id == l.control.channel) {
            set_hid_field(out.data, l.control.number, l.control.bit, l.control.size, static_cast<u32>(value));
            out.dirty = true;
            return;
        }
    }
}

/// Gives the output reports that changed, and marks them as given.
void ControlMapper::take_reports(std::vector<HidReport>& out) {
    for (auto& r : hid_outputs_) {
        if (r.dirty) {
            out.push_back({r.id, r.data});
            r.dirty = false;
        }
    }
}

/// Writes every HID light and gives all output reports.
void ControlMapper::refresh_reports(std::vector<HidReport>& out) {
    for (usize i = 0; i < preset_.lights.size(); ++i) {
        const auto& l = preset_.lights[i];
        if (l.control.kind == ControlKind::hid) {
            write_hid_light(i, light_values_[i] < 0 ? l.off : light_values_[i]);
        }
    }
    for (auto& r : hid_outputs_) {
        out.push_back({r.id, r.data});
        r.dirty = false;
    }
}

/// Keeps the value of the application for the soft takeover of an action.
void ControlMapper::set_value(std::string_view action, int target, f64 value) {
    value = std::clamp(value, 0.0, 1.0);
    for (usize i = 0; i < preset_.bindings.size(); ++i) {
        const auto& b = preset_.bindings[i];
        if (b.action != action || b.target != target || b.encoding != Encoding::absolute) {
            continue;
        }
        auto& s = states_[i];
        if (b.soft_takeover && (s.last < 0.0 || std::abs(value - s.last) > threshold_)) {
            s.caught = false;
        }
        s.app = value;
    }
}

/// Adds the messages of the lights of a state whose value changes.
void ControlMapper::feedback(std::string_view action, int target, f64 value, std::vector<MidiMessage>& out) {
    value = std::clamp(value, 0.0, 1.0);
    for (usize i = 0; i < preset_.lights.size(); ++i) {
        const auto& l = preset_.lights[i];
        if (l.action != action || l.target != target) {
            continue;
        }
        int byte = 0;
        if (l.scaled) {
            byte = static_cast<int>(std::lround(l.off + value * (static_cast<f64>(l.on) - l.off)));
        } else {
            byte = value >= 0.5 ? l.on : l.off;
        }
        if (light_values_[i] == byte) {
            continue;
        }
        light_values_[i] = byte;
        if (l.control.kind == ControlKind::hid) {
            write_hid_light(i, byte);
            continue;
        }
        const auto data = static_cast<u8>(byte);
        const auto number = static_cast<u8>(l.control.number);
        out.push_back(l.control.kind == ControlKind::note ? note_on(l.control.channel, number, data)
                                                          : control_change(l.control.channel, number, data));
    }
}

/// Adds a message for each light with its last value.
void ControlMapper::refresh(std::vector<MidiMessage>& out) const {
    for (usize i = 0; i < preset_.lights.size(); ++i) {
        const auto& l = preset_.lights[i];
        if (l.control.kind == ControlKind::hid) {
            continue;
        }
        const auto data = static_cast<u8>(light_values_[i] < 0 ? l.off : light_values_[i]);
        const auto number = static_cast<u8>(l.control.number);
        out.push_back(l.control.kind == ControlKind::note ? note_on(l.control.channel, number, data)
                                                          : control_change(l.control.channel, number, data));
    }
}

}  // namespace dc::control

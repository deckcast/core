// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/preset.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>

namespace dc::control {

namespace {

using nlohmann::json;

constexpr ControlKind all_kinds[] = {ControlKind::note,       ControlKind::cc,   ControlKind::cc14,
                                     ControlKind::pitch_bend, ControlKind::nrpn, ControlKind::channel_pressure,
                                     ControlKind::hid};
constexpr Encoding all_encodings[] = {Encoding::absolute,        Encoding::button,        Encoding::relative_twos,
                                      Encoding::relative_offset, Encoding::relative_sign, Encoding::counter};

/// The highest byte of a HID field.
constexpr int max_hid_byte = 4095;

/// Gives the highest number of a control kind.
int max_number(ControlKind kind) noexcept {
    switch (kind) {
        case ControlKind::note:
        case ControlKind::cc: return 127;
        case ControlKind::cc14: return 31;
        case ControlKind::nrpn: return 16383;
        case ControlKind::hid: return max_hid_byte;
        default: return 0;
    }
}

/// Tells if a control kind can give values with an encoding.
bool encoding_allowed(ControlKind kind, Encoding encoding) noexcept {
    switch (kind) {
        case ControlKind::note: return encoding == Encoding::button || encoding == Encoding::absolute;
        case ControlKind::cc: return encoding != Encoding::counter;
        case ControlKind::nrpn: return encoding != Encoding::button && encoding != Encoding::counter;
        case ControlKind::hid:
            return encoding == Encoding::absolute || encoding == Encoding::button ||
                   encoding == Encoding::relative_twos || encoding == Encoding::counter;
        default: return encoding == Encoding::absolute;
    }
}

/// Gives a description of a control for messages, with the channel from 1.
std::string describe(const ControlId& control) {
    if (control.kind == ControlKind::hid) {
        return "HID report " + std::to_string(control.channel) + " byte " + std::to_string(control.number) + " bit " +
               std::to_string(control.bit) + " size " + std::to_string(control.size);
    }
    return std::string(to_string(control.kind)) + " " + std::to_string(control.number) + " on channel " +
           std::to_string(control.channel + 1);
}

/// Checks the ranges of a control.
Result<void> check_control(const ControlId& control) {
    if (control.kind == ControlKind::hid) {
        if (control.number > max_hid_byte || control.bit > 7 || control.size < 1 || control.size > 32) {
            return fail(ErrorCode::invalid_argument, "The field of " + describe(control) + " is out of range.");
        }
        return {};
    }
    if (control.bit != 0 || control.size != 0) {
        return fail(ErrorCode::invalid_argument, "Only a HID control has a bit and a size.");
    }
    if (control.channel > 15) {
        return fail(ErrorCode::invalid_argument, "The channel of a control must be 1 to 16.");
    }
    if (control.number > max_number(control.kind)) {
        return fail(ErrorCode::invalid_argument, "The number of " + describe(control) + " is out of range.");
    }
    return {};
}

/// Tells if two controls use the same MIDI messages. A 14-bit CC also uses its LSB controller.
bool overlaps(const ControlId& a, const ControlId& b) noexcept {
    if (a.channel != b.channel) {
        return false;
    }
    if (a.kind == ControlKind::hid || b.kind == ControlKind::hid) {
        if (a.kind != b.kind) {
            return false;
        }
        const int a_first = a.number * 8 + a.bit;
        const int b_first = b.number * 8 + b.bit;
        return a_first < b_first + b.size && b_first < a_first + a.size;
    }
    if (a == b) {
        return true;
    }
    const auto cc_numbers = [](const ControlId& c, int& first, int& second) {
        first = -1;
        second = -1;
        if (c.kind == ControlKind::cc) {
            first = c.number;
        } else if (c.kind == ControlKind::cc14) {
            first = c.number;
            second = c.number + 32;
        }
    };
    int a1 = 0;
    int a2 = 0;
    int b1 = 0;
    int b2 = 0;
    cc_numbers(a, a1, a2);
    cc_numbers(b, b1, b2);
    if (a1 < 0 || b1 < 0) {
        return false;
    }
    return a1 == b1 || a1 == b2 || (a2 >= 0 && (a2 == b1 || a2 == b2));
}

/// Gives the lower-case form of ASCII text.
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Reads a string field, or gives the fallback when it is missing.
Result<std::string> get_string(const json& object, const char* key, std::string fallback = {}) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return fallback;
    }
    if (!it->is_string()) {
        return fail(ErrorCode::parse, std::string("The field \"") + key + "\" must be text.");
    }
    return it->get<std::string>();
}

/// Reads an integer field, or gives the fallback when it is missing.
Result<long long> get_int(const json& object, const char* key, long long fallback) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return fallback;
    }
    if (!it->is_number_integer()) {
        return fail(ErrorCode::parse, std::string("The field \"") + key + "\" must be an integer.");
    }
    return it->get<long long>();
}

/// Reads a boolean field, or gives the fallback when it is missing.
Result<bool> get_bool(const json& object, const char* key, bool fallback) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return fallback;
    }
    if (!it->is_boolean()) {
        return fail(ErrorCode::parse, std::string("The field \"") + key + "\" must be true or false.");
    }
    return it->get<bool>();
}

/// Reads the "mode" field of a button.
Result<ButtonMode> get_mode(const json& object) {
    auto text = get_string(object, "mode", "momentary");
    if (!text) {
        return text.error();
    }
    if (text.value() == "momentary") {
        return ButtonMode::momentary;
    }
    if (text.value() == "toggle") {
        return ButtonMode::toggle;
    }
    return fail(ErrorCode::parse, "The mode \"" + text.value() + "\" is not momentary or toggle.");
}

/// Reads the "control" object of a binding, a modifier or a light.
Result<ControlId> get_control(const json& object) {
    const auto it = object.find("control");
    if (it == object.end() || !it->is_object()) {
        return fail(ErrorCode::parse, "Each binding, modifier and light must have a \"control\" object.");
    }
    auto type = get_string(*it, "type");
    if (!type) {
        return type.error();
    }
    std::optional<ControlKind> kind;
    for (const auto k : all_kinds) {
        if (type.value() == to_string(k)) {
            kind = k;
        }
    }
    if (!kind) {
        return fail(ErrorCode::parse, "The control type \"" + type.value() + "\" is not known.");
    }
    if (*kind == ControlKind::hid) {
        auto report = get_int(*it, "report", 0);
        auto byte = get_int(*it, "byte", 0);
        auto bit = get_int(*it, "bit", 0);
        auto size = get_int(*it, "size", 1);
        for (const Error* e : {report ? nullptr : &report.error(), byte ? nullptr : &byte.error(),
                               bit ? nullptr : &bit.error(), size ? nullptr : &size.error()}) {
            if (e != nullptr) {
                return *e;
            }
        }
        if (report.value() < 0 || report.value() > 255 || byte.value() < 0 || byte.value() > max_hid_byte ||
            bit.value() < 0 || bit.value() > 7 || size.value() < 1 || size.value() > 32) {
            return fail(ErrorCode::invalid_argument, "A HID field is out of range.");
        }
        return ControlId{ControlKind::hid, static_cast<std::uint8_t>(report.value()),
                         static_cast<std::uint16_t>(byte.value()), static_cast<std::uint8_t>(bit.value()),
                         static_cast<std::uint8_t>(size.value())};
    }
    auto channel = get_int(*it, "channel", 1);
    auto number = get_int(*it, "number", 0);
    if (!channel) {
        return channel.error();
    }
    if (!number) {
        return number.error();
    }
    if (channel.value() < 1 || channel.value() > 16) {
        return fail(ErrorCode::invalid_argument, "The channel of a control must be 1 to 16.");
    }
    if (number.value() < 0 || number.value() > 16383) {
        return fail(ErrorCode::invalid_argument, "The number of a control is out of range.");
    }
    return ControlId{*kind, static_cast<std::uint8_t>(channel.value() - 1), static_cast<std::uint16_t>(number.value())};
}

/// Gives the JSON object of a control, with the channel from 1.
json control_json(const ControlId& control) {
    if (control.kind == ControlKind::hid) {
        return json{{"type", "hid"},
                    {"report", control.channel},
                    {"byte", control.number},
                    {"bit", control.bit},
                    {"size", control.size}};
    }
    return json{{"type", to_string(control.kind)}, {"channel", control.channel + 1}, {"number", control.number}};
}

/// Reads one binding.
Result<Binding> get_binding(const json& item) {
    if (!item.is_object()) {
        return fail(ErrorCode::parse, "Each binding must be an object.");
    }
    Binding b;
    auto action = get_string(item, "action");
    auto target = get_int(item, "target", -1);
    auto control = get_control(item);
    auto encoding = get_string(item, "encoding", "absolute");
    auto mode = get_mode(item);
    auto layer = get_string(item, "layer");
    auto invert = get_bool(item, "invert", false);
    auto soft = get_bool(item, "soft_takeover", false);
    for (const Error* e :
         {action ? nullptr : &action.error(), target ? nullptr : &target.error(), control ? nullptr : &control.error(),
          encoding ? nullptr : &encoding.error(), mode ? nullptr : &mode.error(), layer ? nullptr : &layer.error(),
          invert ? nullptr : &invert.error(), soft ? nullptr : &soft.error()}) {
        if (e != nullptr) {
            return *e;
        }
    }
    b.action = action.value();
    if (target.value() < -1 || target.value() > 1000000) {
        return fail(ErrorCode::invalid_argument, "The target of a binding is out of range.");
    }
    b.target = static_cast<int>(target.value());
    b.control = control.value();
    bool found = false;
    for (const auto e : all_encodings) {
        if (encoding.value() == to_string(e)) {
            b.encoding = e;
            found = true;
        }
    }
    if (!found) {
        return fail(ErrorCode::parse, "The encoding \"" + encoding.value() + "\" is not known.");
    }
    b.mode = mode.value();
    b.layer = layer.value();
    b.invert = invert.value();
    b.soft_takeover = soft.value();
    if (const auto it = item.find("sensitivity"); it != item.end()) {
        if (!it->is_number()) {
            return fail(ErrorCode::parse, "The field \"sensitivity\" must be a number.");
        }
        b.sensitivity = it->get<double>();
    }
    return b;
}

/// Reads one modifier.
Result<Modifier> get_modifier(const json& item) {
    if (!item.is_object()) {
        return fail(ErrorCode::parse, "Each modifier must be an object.");
    }
    auto layer = get_string(item, "layer");
    auto control = get_control(item);
    auto mode = get_mode(item);
    if (!layer) {
        return layer.error();
    }
    if (!control) {
        return control.error();
    }
    if (!mode) {
        return mode.error();
    }
    return Modifier{layer.value(), control.value(), mode.value()};
}

/// Reads one light.
Result<Light> get_light(const json& item) {
    if (!item.is_object()) {
        return fail(ErrorCode::parse, "Each light must be an object.");
    }
    auto action = get_string(item, "action");
    auto target = get_int(item, "target", -1);
    auto control = get_control(item);
    auto on = get_int(item, "on", 127);
    auto off = get_int(item, "off", 0);
    auto scaled = get_bool(item, "scaled", false);
    for (const Error* e :
         {action ? nullptr : &action.error(), target ? nullptr : &target.error(), control ? nullptr : &control.error(),
          on ? nullptr : &on.error(), off ? nullptr : &off.error(), scaled ? nullptr : &scaled.error()}) {
        if (e != nullptr) {
            return *e;
        }
    }
    if (on.value() < 0 || on.value() > 255 || off.value() < 0 || off.value() > 255) {
        return fail(ErrorCode::invalid_argument, "The on and off values of a light must be 0 to 255.");
    }
    if (target.value() < -1 || target.value() > 1000000) {
        return fail(ErrorCode::invalid_argument, "The target of a light is out of range.");
    }
    return Light{action.value(),
                 static_cast<int>(target.value()),
                 control.value(),
                 static_cast<std::uint8_t>(on.value()),
                 static_cast<std::uint8_t>(off.value()),
                 scaled.value()};
}

/// Reads one HID output report.
Result<HidOutputReport> get_output_report(const json& item) {
    if (!item.is_object()) {
        return fail(ErrorCode::parse, "Each output report must be an object.");
    }
    auto id = get_int(item, "id", 0);
    auto size = get_int(item, "size", 0);
    if (!id) {
        return id.error();
    }
    if (!size) {
        return size.error();
    }
    if (id.value() < 0 || id.value() > 255 || size.value() < 1 || size.value() > 4096) {
        return fail(ErrorCode::invalid_argument,
                    "A HID output report needs an ID of 0 to 255 and a size of 1 to 4096.");
    }
    return HidOutputReport{static_cast<std::uint8_t>(id.value()), static_cast<std::uint16_t>(size.value())};
}

}  // namespace

/// Gives the English name of a value, for logs and for the JSON.
const char* to_string(ControlKind kind) noexcept {
    switch (kind) {
        case ControlKind::note: return "note";
        case ControlKind::cc: return "cc";
        case ControlKind::cc14: return "cc14";
        case ControlKind::pitch_bend: return "pitch_bend";
        case ControlKind::nrpn: return "nrpn";
        case ControlKind::channel_pressure: return "channel_pressure";
        case ControlKind::hid: return "hid";
    }
    return "unknown";
}

/// Gives the English name of a value, for logs and for the JSON.
const char* to_string(Encoding encoding) noexcept {
    switch (encoding) {
        case Encoding::absolute: return "absolute";
        case Encoding::button: return "button";
        case Encoding::relative_twos: return "relative_twos";
        case Encoding::relative_offset: return "relative_offset";
        case Encoding::relative_sign: return "relative_sign";
        case Encoding::counter: return "counter";
    }
    return "unknown";
}

/// Checks the ranges, the encodings and the conflicts of a preset.
Result<void> validate_preset(const Preset& preset) {
    bool midi = false;
    bool hid = !preset.output_reports.empty();
    /// Notes the kind of a control, for the check that a preset is MIDI or HID.
    const auto note_kind = [&](const ControlId& c) { (c.kind == ControlKind::hid ? hid : midi) = true; };
    for (const auto& m : preset.modifiers) {
        note_kind(m.control);
    }
    for (const auto& b : preset.bindings) {
        note_kind(b.control);
    }
    for (const auto& l : preset.lights) {
        note_kind(l.control);
    }
    if (midi && hid) {
        return fail(ErrorCode::invalid_argument, "A preset cannot have both MIDI and HID controls.");
    }
    for (std::size_t i = 0; i < preset.output_reports.size(); ++i) {
        const auto& r = preset.output_reports[i];
        if (r.size < 1 || r.size > 4096) {
            return fail(ErrorCode::invalid_argument, "The size of a HID output report must be 1 to 4096 bytes.");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (preset.output_reports[j].id == r.id) {
                return fail(ErrorCode::conflict, "Two HID output reports have the ID " + std::to_string(r.id) + ".");
            }
        }
    }
    for (const auto& m : preset.modifiers) {
        if (auto ok = check_control(m.control); !ok) {
            return ok;
        }
        if (m.layer.empty()) {
            return fail(ErrorCode::invalid_argument, "A modifier must name a layer.");
        }
        if (m.control.kind != ControlKind::note && m.control.kind != ControlKind::cc &&
            m.control.kind != ControlKind::hid) {
            return fail(ErrorCode::invalid_argument, "A modifier must be a note, a 7-bit CC or a HID field.");
        }
    }
    for (std::size_t i = 0; i < preset.bindings.size(); ++i) {
        const auto& b = preset.bindings[i];
        if (auto ok = check_control(b.control); !ok) {
            return ok;
        }
        if (b.action.empty()) {
            return fail(ErrorCode::invalid_argument, "A binding must name an action.");
        }
        if (!encoding_allowed(b.control.kind, b.encoding)) {
            return fail(ErrorCode::invalid_argument, std::string("The encoding ") + to_string(b.encoding) +
                                                         " is not possible for " + describe(b.control) + ".");
        }
        if (!(b.sensitivity > 0.0) || !std::isfinite(b.sensitivity)) {
            return fail(ErrorCode::invalid_argument, "The sensitivity of a binding must be more than 0.");
        }
        if (b.soft_takeover && b.encoding != Encoding::absolute) {
            return fail(ErrorCode::invalid_argument, "Soft takeover is only for absolute controls.");
        }
        for (std::size_t j = 0; j < i; ++j) {
            const auto& other = preset.bindings[j];
            if (other.layer == b.layer && overlaps(other.control, b.control)) {
                return fail(ErrorCode::conflict, "Two bindings use " + describe(b.control) + " in the same layer.");
            }
        }
        for (const auto& m : preset.modifiers) {
            if (overlaps(m.control, b.control)) {
                return fail(ErrorCode::conflict, "A modifier and a binding both use " + describe(b.control) + ".");
            }
        }
    }
    for (std::size_t i = 0; i < preset.modifiers.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (overlaps(preset.modifiers[i].control, preset.modifiers[j].control)) {
                return fail(ErrorCode::conflict, "Two modifiers use " + describe(preset.modifiers[i].control) + ".");
            }
        }
    }
    for (const auto& l : preset.lights) {
        if (auto ok = check_control(l.control); !ok) {
            return ok;
        }
        if (l.action.empty()) {
            return fail(ErrorCode::invalid_argument, "A light must name a state.");
        }
        if (l.control.kind == ControlKind::hid) {
            if (l.control.size > 8) {
                return fail(ErrorCode::invalid_argument, "A HID light must be a field of 1 to 8 bits.");
            }
            const unsigned top = (1U << l.control.size) - 1U;
            if (l.on > top || l.off > top) {
                return fail(ErrorCode::invalid_argument,
                            "The on and off values of " + describe(l.control) + " do not fit in the field.");
            }
            const auto report = std::find_if(preset.output_reports.begin(), preset.output_reports.end(),
                                             [&](const HidOutputReport& r) { return r.id == l.control.channel; });
            if (report == preset.output_reports.end()) {
                return fail(ErrorCode::invalid_argument,
                            "The preset has no output report " + std::to_string(l.control.channel) + " for a light.");
            }
            if (l.control.number * 8 + l.control.bit + l.control.size > report->size * 8) {
                return fail(ErrorCode::invalid_argument,
                            "The light " + describe(l.control) + " is after the end of its output report.");
            }
            continue;
        }
        if (l.control.kind != ControlKind::note && l.control.kind != ControlKind::cc) {
            return fail(ErrorCode::invalid_argument, "A light must be a note, a 7-bit CC or a HID field.");
        }
        if (l.on > 127 || l.off > 127) {
            return fail(ErrorCode::invalid_argument, "The on and off values of a MIDI light must be 0 to 127.");
        }
    }
    return {};
}

/// Reads the JSON text of a preset and checks it.
Result<Preset> parse_preset(std::string_view text) {
    const auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        return fail(ErrorCode::parse, "A preset must be a JSON object.");
    }
    auto format = get_int(doc, "format", preset_format);
    if (!format) {
        return format.error();
    }
    if (format.value() > preset_format) {
        return fail(ErrorCode::unsupported, "The preset has a newer format (" + std::to_string(format.value()) + ").");
    }
    if (format.value() < 1) {
        return fail(ErrorCode::parse, "The format of a preset must be 1 or more.");
    }
    Preset preset;
    auto name = get_string(doc, "name");
    auto device = get_string(doc, "device");
    if (!name) {
        return name.error();
    }
    if (!device) {
        return device.error();
    }
    preset.name = name.value();
    preset.device = device.value();
    auto usage_page = get_int(doc, "hid_usage_page", 0);
    if (!usage_page) {
        return usage_page.error();
    }
    if (usage_page.value() < 0 || usage_page.value() > 0xFFFF) {
        return fail(ErrorCode::invalid_argument, "The HID usage page must be 0 to 65535.");
    }
    preset.hid_usage_page = static_cast<std::uint16_t>(usage_page.value());
    /// Reads each item of an array field with a reader function.
    const auto read_array = [&doc](const char* key, auto reader, auto& out) -> Result<void> {
        const auto it = doc.find(key);
        if (it == doc.end()) {
            return {};
        }
        if (!it->is_array()) {
            return fail(ErrorCode::parse, std::string("The field \"") + key + "\" must be an array.");
        }
        for (const auto& item : *it) {
            auto value = reader(item);
            if (!value) {
                return value.error();
            }
            out.push_back(std::move(value).value());
        }
        return {};
    };
    if (auto ok = read_array("modifiers", get_modifier, preset.modifiers); !ok) {
        return ok.error();
    }
    if (auto ok = read_array("bindings", get_binding, preset.bindings); !ok) {
        return ok.error();
    }
    if (auto ok = read_array("lights", get_light, preset.lights); !ok) {
        return ok.error();
    }
    if (auto ok = read_array("output_reports", get_output_report, preset.output_reports); !ok) {
        return ok.error();
    }
    if (auto ok = validate_preset(preset); !ok) {
        return ok.error();
    }
    return preset;
}

/// Gives the JSON text of a preset, with all fields.
std::string preset_json(const Preset& preset) {
    json doc{{"format", preset_format}, {"name", preset.name}, {"device", preset.device}};
    auto modifiers = json::array();
    for (const auto& m : preset.modifiers) {
        modifiers.push_back({{"layer", m.layer},
                             {"control", control_json(m.control)},
                             {"mode", m.mode == ButtonMode::toggle ? "toggle" : "momentary"}});
    }
    auto bindings = json::array();
    for (const auto& b : preset.bindings) {
        bindings.push_back({{"action", b.action},
                            {"target", b.target},
                            {"control", control_json(b.control)},
                            {"encoding", to_string(b.encoding)},
                            {"mode", b.mode == ButtonMode::toggle ? "toggle" : "momentary"},
                            {"layer", b.layer},
                            {"invert", b.invert},
                            {"soft_takeover", b.soft_takeover},
                            {"sensitivity", b.sensitivity}});
    }
    auto lights = json::array();
    for (const auto& l : preset.lights) {
        lights.push_back({{"action", l.action},
                          {"target", l.target},
                          {"control", control_json(l.control)},
                          {"on", l.on},
                          {"off", l.off},
                          {"scaled", l.scaled}});
    }
    doc["modifiers"] = std::move(modifiers);
    doc["bindings"] = std::move(bindings);
    doc["lights"] = std::move(lights);
    if (is_hid_preset(preset)) {
        auto reports = json::array();
        for (const auto& r : preset.output_reports) {
            reports.push_back({{"id", r.id}, {"size", r.size}});
        }
        doc["hid_usage_page"] = preset.hid_usage_page;
        doc["output_reports"] = std::move(reports);
    }
    return doc.dump(2);
}

/// Tells if a preset has HID controls or output reports.
bool is_hid_preset(const Preset& preset) noexcept {
    /// Tells if a control is a HID field.
    const auto is_hid = [](const auto& item) { return item.control.kind == ControlKind::hid; };
    return !preset.output_reports.empty() || std::any_of(preset.bindings.begin(), preset.bindings.end(), is_hid) ||
           std::any_of(preset.modifiers.begin(), preset.modifiers.end(), is_hid) ||
           std::any_of(preset.lights.begin(), preset.lights.end(), is_hid);
}

/// Tells if the device text of a preset is part of a device name, without case.
bool preset_matches(const Preset& preset, std::string_view device_name) noexcept {
    if (preset.device.empty()) {
        return false;
    }
    try {
        return lower(device_name).find(lower(preset.device)) != std::string::npos;
    } catch (...) {
        return false;
    }
}

/// Gives the index of the preset with the longest matching device text, or -1.
int choose_preset(std::span<const Preset> presets, std::string_view device_name) noexcept {
    int best = -1;
    std::size_t best_size = 0;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (preset_matches(presets[i], device_name) && presets[i].device.size() > best_size) {
            best = static_cast<int>(i);
            best_size = presets[i].device.size();
        }
    }
    return best;
}

}  // namespace dc::control

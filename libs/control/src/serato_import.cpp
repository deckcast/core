// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/control/serato_import.hpp>

#include <pugixml.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

namespace dc::control {

namespace {

/// Reads a whole number attribute. Gives fallback when the attribute is missing or is not a number
/// from 0 to 65535.
int int_attribute(const pugi::xml_node& node, const char* name, int fallback) {
    const auto attribute = node.attribute(name);
    if (!attribute) {
        return fallback;
    }
    const std::string_view text = attribute.value();
    if (text.empty() || text.size() > 5) {
        return fallback;
    }
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return fallback;
        }
        value = value * 10 + (c - '0');
    }
    return value <= 65535 ? value : fallback;
}

/// Gives the function name of an action element: the element name, and the slot after a dot when
/// the slot is not 0.
std::string function_name(const pugi::xml_node& action) {
    std::string name = action.name();
    const int slot = int_attribute(action, "slot_id", 0);
    if (slot > 0) {
        name += "." + std::to_string(slot);
    }
    return name;
}

/// Gives the alias value of a translation, for example "on", or fallback.
int alias_value(const pugi::xml_node& translation, const char* name, int fallback) {
    for (const auto& alias : translation.children("alias")) {
        if (std::strcmp(alias.attribute("name").value(), name) == 0) {
            return int_attribute(alias, "value", fallback);
        }
    }
    return fallback;
}

/// Tells if two controls of the same layer conflict, with the rule of validate_preset() for notes
/// and 7-bit CCs.
bool same_control(const ControlId& a, const ControlId& b) noexcept {
    return a.kind == b.kind && a.channel == b.channel && a.number == b.number;
}

/// Tells if text ends with a suffix, without case.
bool ends_with_ci(std::string_view text, std::string_view suffix) noexcept {
    if (text.size() < suffix.size()) {
        return false;
    }
    const auto tail = text.substr(text.size() - suffix.size());
    return std::equal(tail.begin(), tail.end(), suffix.begin(), [](char a, char b) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        return lower(a) == lower(b);
    });
}

}  // namespace

/// Reads the controls of a Serato MIDI preset into a preset.
Result<SeratoImport> import_serato_xml(std::string_view text, std::string_view name,
                                       const SeratoImportOptions& options) {
    pugi::xml_document document;
    const auto parsed = document.load_buffer(text.data(), text.size());
    if (!parsed) {
        return fail(ErrorCode::parse, std::string("The text is not XML: ") + parsed.description() + ".");
    }
    const auto midi = document.child("midi");
    if (!midi) {
        return fail(ErrorCode::parse, "The text is not a Serato MIDI preset: it has no midi element.");
    }
    SeratoImport out;
    out.preset.name = std::string(name);
    out.preset.device = std::string(name);
    const auto action_of = [&](const std::string& function, std::string& action) {
        if (const auto found = options.actions.find(function); found != options.actions.end()) {
            action = found->second;
            return true;
        }
        if (options.keep_unmapped) {
            action = "serato." + function;
            return true;
        }
        return false;
    };
    int index = 0;
    for (const auto& control : midi.children("control")) {
        ++index;
        const std::string label = "Control " + std::to_string(index);
        const std::string_view event_type = control.attribute("event_type").value();
        ControlId id;
        if (event_type == "Note On") {
            id.kind = ControlKind::note;
        } else if (event_type == "Control Change") {
            id.kind = ControlKind::cc;
        } else {
            out.notes.push_back(label + ": the event type \"" + std::string(event_type) + "\" is not supported.");
            continue;
        }
        const int channel = int_attribute(control, "channel", 0);
        const int number = int_attribute(control, "control", -1);
        if (channel < 1 || channel > 16 || number < 0 || number > 127) {
            out.notes.push_back(label + ": the channel or the control number is not valid.");
            continue;
        }
        id.channel = static_cast<std::uint8_t>(channel - 1);
        id.number = static_cast<std::uint16_t>(number);
        for (const auto& userio : control.children("userio")) {
            const std::string_view event = userio.attribute("event").value();
            const bool click = event == "click";
            if (!click && event != "output") {
                out.notes.push_back(label + ": the event \"" + std::string(event) + "\" is not supported.");
                continue;
            }
            for (const auto& element : userio.children()) {
                if (element.type() != pugi::node_element) {
                    continue;
                }
                const auto function = function_name(element);
                std::string action;
                if (!action_of(function, action)) {
                    out.notes.push_back(label + ": the function " + function + " has no action.");
                    continue;
                }
                const int deck = int_attribute(element, "deck_id", -1);
                const int target = deck >= 0 && deck < 64 ? deck : -1;
                const auto translation = element.child("translation");
                if (click) {
                    const auto used = std::find_if(out.preset.bindings.begin(), out.preset.bindings.end(),
                                                   [&](const Binding& b) { return same_control(b.control, id); });
                    if (used != out.preset.bindings.end()) {
                        if (used->action != action || used->target != target) {
                            out.notes.push_back(label + ": another control already uses " + std::string(event_type) +
                                                " " + std::to_string(number) + " on channel " +
                                                std::to_string(channel) + ".");
                        }
                        continue;
                    }
                    Binding binding;
                    binding.action = action;
                    binding.target = target;
                    binding.control = id;
                    binding.encoding = Encoding::button;
                    if (std::string_view(translation.attribute("behaviour").value()) == "toggle") {
                        binding.mode = ButtonMode::toggle;
                    }
                    out.preset.bindings.push_back(std::move(binding));
                    continue;
                }
                Light light;
                light.action = action;
                light.target = target;
                light.control = id;
                light.on = static_cast<std::uint8_t>(std::min(alias_value(translation, "on", 127), 127));
                light.off = static_cast<std::uint8_t>(std::min(alias_value(translation, "off", 0), 127));
                const bool repeated =
                    std::any_of(out.preset.lights.begin(), out.preset.lights.end(), [&](const Light& l) {
                        return l.action == light.action && l.target == light.target &&
                               same_control(l.control, light.control) && l.on == light.on && l.off == light.off;
                    });
                if (!repeated) {
                    out.preset.lights.push_back(std::move(light));
                }
            }
        }
    }
    if (auto ok = validate_preset(out.preset); !ok) {
        return fail(ErrorCode::internal, "The imported preset is not valid: " + ok.error().message);
    }
    return out;
}

/// Reads a Serato MIDI preset file and names the preset after the file.
Result<SeratoImport> import_serato_file(const std::filesystem::path& path, const SeratoImportOptions& options) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return fail(ErrorCode::not_found, "The file " + path.string() + " does not exist.");
    }
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    if (!file && !file.eof()) {
        return fail(ErrorCode::io, "Cannot read the file " + path.string() + ".");
    }
    return import_serato_xml(text.str(), path.stem().string(), options);
}

/// Imports the preset files of a folder in the order of their names.
Result<std::vector<SeratoFileImport>> import_serato_folder(const std::filesystem::path& folder,
                                                           const SeratoImportOptions& options) {
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        return fail(ErrorCode::not_found, "The folder " + folder.string() + " does not exist.");
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.is_regular_file(error) && ends_with_ci(entry.path().filename().string(), ".xml")) {
            files.push_back(entry.path());
        }
    }
    if (error) {
        return fail(ErrorCode::io, "Cannot list the folder " + folder.string() + ".");
    }
    std::sort(files.begin(), files.end());
    std::vector<SeratoFileImport> out;
    out.reserve(files.size());
    for (auto& file : files) {
        auto result = import_serato_file(file, options);
        out.push_back({std::move(file), std::move(result)});
    }
    return out;
}

}  // namespace dc::control

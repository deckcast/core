// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/control/rekordbox_import.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <sstream>

namespace dc::control {

namespace {

/// The columns of a mapping row.
enum Column : std::size_t {
    col_name = 0,
    col_function = 1,
    col_type = 2,
    col_input = 3,
    col_input_deck = 4,  ///< The first of the four deck columns of the input.
    col_output = 8,
    col_output_deck = 9,  ///< The first of the four deck columns of the output.
};

/// The number of deck columns.
constexpr std::size_t deck_count = 4;

/// Gives text without spaces, tabs and line ends at the two ends.
std::string_view trim(std::string_view text) noexcept {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

/// Splits a row at the commas. The files have no quotes.
std::vector<std::string> split(std::string_view line) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (true) {
        const auto comma = line.find(',', start);
        out.emplace_back(
            trim(line.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start)));
        if (comma == std::string_view::npos) {
            return out;
        }
        start = comma + 1;
    }
}

/// Gives the value of a hexadecimal digit, or -1.
int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// A MIDI message of a row: the status byte and the first data byte.
struct Message {
    std::uint8_t status{0};
    std::uint8_t data{0};
};

/// Reads four hexadecimal digits, for example "9058". Gives nothing for other text or a data byte
/// over 127.
std::optional<Message> parse_message(std::string_view text) noexcept {
    if (text.size() != 4) {
        return std::nullopt;
    }
    std::array<int, 4> digits{};
    for (std::size_t i = 0; i < 4; ++i) {
        digits[i] = hex_digit(text[i]);
        if (digits[i] < 0) {
            return std::nullopt;
        }
    }
    const int status = digits[0] * 16 + digits[1];
    const int data = digits[2] * 16 + digits[3];
    if (status < 0x80 || data > 127) {
        return std::nullopt;
    }
    return Message{static_cast<std::uint8_t>(status), static_cast<std::uint8_t>(data)};
}

/// Reads a deck column: a channel of 0 to 15. Gives -1 for an empty column and -2 for other text.
int parse_channel(std::string_view text) noexcept {
    if (text.empty()) {
        return -1;
    }
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return -2;
        }
        value = value * 10 + (c - '0');
        if (value > 15) {
            return -2;
        }
    }
    return value;
}

/// Tells if text ends with a suffix.
bool ends_with(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

/// Tells if two controls of the same layer conflict, with the rule of validate_preset().
bool overlaps(const ControlId& a, const ControlId& b) noexcept {
    if (a.channel != b.channel) {
        return false;
    }
    if (a == b) {
        return true;
    }
    const auto first = [](const ControlId& c) {
        return c.kind == ControlKind::cc || c.kind == ControlKind::cc14 ? c.number : -1;
    };
    const auto second = [](const ControlId& c) { return c.kind == ControlKind::cc14 ? c.number + 32 : -1; };
    const int a1 = first(a);
    const int b1 = first(b);
    if (a1 < 0 || b1 < 0) {
        return false;
    }
    const int a2 = second(a);
    const int b2 = second(b);
    return a1 == b1 || a1 == b2 || (a2 >= 0 && (a2 == b1 || a2 == b2));
}

/// How the type of a row becomes a control.
struct Shape {
    bool known{false};                      ///< The importer knows the type.
    Encoding encoding{Encoding::absolute};  ///< The encoding of the binding.
    bool high_resolution{false};            ///< A 14-bit control change.
};

/// Gives the shape of a row type.
Shape shape_of(std::string_view type, const RekordboxImportOptions& options) noexcept {
    if (type == "KnobSliderHiRes") {
        return {true, Encoding::absolute, true};
    }
    if (type == "KnobSlider") {
        return {true, Encoding::absolute, false};
    }
    if (type == "Rotary") {
        return {true, options.rotary, false};
    }
    if (type == "JogRotate" || type == "JogScratch") {
        return {true, options.jog, false};
    }
    if (type == "Button" || type == "JogTouch" || ends_with(type, "Pad")) {
        return {true, Encoding::button, false};
    }
    return {};
}

/// Gives the control of an input message on a channel, or nothing when the shape cannot use it.
std::optional<ControlId> input_control(const Message& m, std::uint8_t channel, const Shape& shape) noexcept {
    const int kind = m.status >> 4;
    if (kind == 0x8 || kind == 0x9) {
        if (shape.encoding != Encoding::button) {
            return std::nullopt;
        }
        return ControlId{ControlKind::note, channel, m.data};
    }
    if (kind == 0xB) {
        if (shape.high_resolution) {
            if (m.data > 31) {
                return std::nullopt;
            }
            return ControlId{ControlKind::cc14, channel, m.data};
        }
        return ControlId{ControlKind::cc, channel, m.data};
    }
    if (kind == 0xE && shape.encoding == Encoding::absolute) {
        return ControlId{ControlKind::pitch_bend, channel, 0};
    }
    return std::nullopt;
}

/// Gives the channels and targets of a row: one for each deck column that has a channel, or the
/// channel of the message with target -1 when no deck column has one.
std::vector<std::pair<std::uint8_t, int>> channels(const std::vector<std::string>& row, std::size_t first_deck,
                                                   const Message& m, bool& bad) {
    std::vector<std::pair<std::uint8_t, int>> out;
    bad = false;
    for (std::size_t d = 0; d < deck_count; ++d) {
        const auto index = first_deck + d;
        const int channel = index < row.size() ? parse_channel(row[index]) : -1;
        if (channel == -2) {
            bad = true;
        } else if (channel >= 0) {
            out.emplace_back(static_cast<std::uint8_t>(channel), static_cast<int>(d));
        }
    }
    if (out.empty() && !bad) {
        out.emplace_back(static_cast<std::uint8_t>(m.status & 0x0F), -1);
    }
    return out;
}

/// Gives the text of a file name for a row note.
std::string row_label(std::size_t line, const std::string& name) {
    return "Line " + std::to_string(line) + " (" + name + ")";
}

}  // namespace

/// Reads the rows of a mapping file into a preset.
Result<RekordboxImport> import_rekordbox_csv(std::string_view text, const RekordboxImportOptions& options) {
    RekordboxImport out;
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") {
        text.remove_prefix(3);
    }
    bool header = false;
    std::size_t rows = 0;
    std::size_t line_number = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto end = text.find('\n', start);
        const auto line =
            trim(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
        start = end == std::string_view::npos ? text.size() + 1 : end + 1;
        ++line_number;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const auto row = split(line);
        if (row[0] == "@file") {
            header = true;
            if (row.size() > 2 && !row[2].empty()) {
                out.preset.name = row[2];
                out.preset.device = row[2];
            }
            continue;
        }
        if (!row[0].empty() && row[0].front() == '@') {
            continue;
        }
        ++rows;
        const auto get = [&row](std::size_t i) -> const std::string& {
            static const std::string empty;
            return i < row.size() ? row[i] : empty;
        };
        const std::string& name = row[col_name];
        const std::string function = get(col_function).empty() ? name : get(col_function);
        const auto label = row_label(line_number, name);
        if (function.empty()) {
            out.notes.push_back(label + ": the row has no name.");
            continue;
        }
        std::string action;
        if (const auto found = options.actions.find(function); found != options.actions.end()) {
            action = found->second;
        } else if (options.keep_unmapped) {
            action = "rekordbox." + function;
        } else {
            out.notes.push_back(label + ": the function " + function + " has no action.");
            continue;
        }
        const auto& type = get(col_type);
        const auto shape = shape_of(type, options);
        if (!get(col_input).empty()) {
            const auto message = parse_message(get(col_input));
            if (!shape.known) {
                out.notes.push_back(label + ": the type " + type + " is not supported.");
            } else if (!message) {
                out.notes.push_back(label + ": the input " + get(col_input) + " is not a MIDI message.");
            } else {
                bool bad = false;
                for (const auto& [channel, target] : channels(row, col_input_deck, *message, bad)) {
                    const auto control = input_control(*message, channel, shape);
                    if (!control) {
                        out.notes.push_back(label + ": the input " + get(col_input) + " does not fit the type " + type +
                                            ".");
                        break;
                    }
                    const bool used = std::any_of(out.preset.bindings.begin(), out.preset.bindings.end(),
                                                  [&](const Binding& b) { return overlaps(b.control, *control); });
                    if (used) {
                        out.notes.push_back(label + ": another row already uses its control on channel " +
                                            std::to_string(channel + 1) + ".");
                        continue;
                    }
                    Binding binding;
                    binding.action = action;
                    binding.target = target;
                    binding.control = *control;
                    binding.encoding = shape.encoding;
                    out.preset.bindings.push_back(std::move(binding));
                }
                if (bad) {
                    out.notes.push_back(label + ": an input deck column is not a channel from 0 to 15.");
                }
            }
        }
        if (!get(col_output).empty()) {
            const auto message = parse_message(get(col_output));
            const int kind = message ? message->status >> 4 : 0;
            if (!message || (kind != 0x8 && kind != 0x9 && kind != 0xB)) {
                out.notes.push_back(label + ": the output " + get(col_output) + " is not a note or a CC.");
            } else {
                bool bad = false;
                for (const auto& [channel, target] : channels(row, col_output_deck, *message, bad)) {
                    Light light;
                    light.action = action;
                    light.target = target;
                    light.control = {kind == 0xB ? ControlKind::cc : ControlKind::note, channel, message->data};
                    out.preset.lights.push_back(std::move(light));
                }
                if (bad) {
                    out.notes.push_back(label + ": an output deck column is not a channel from 0 to 15.");
                }
            }
        }
    }
    if (!header && rows == 0) {
        return fail(ErrorCode::parse, "The text is not a rekordbox MIDI mapping file.");
    }
    if (auto ok = validate_preset(out.preset); !ok) {
        return fail(ErrorCode::internal, "The imported preset is not valid: " + ok.error().message);
    }
    return out;
}

/// Reads a mapping file and names a preset with no device after the file.
Result<RekordboxImport> import_rekordbox_file(const std::filesystem::path& path,
                                              const RekordboxImportOptions& options) {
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
    auto result = import_rekordbox_csv(text.str(), options);
    if (!result) {
        return result;
    }
    auto value = std::move(result).value();
    if (value.preset.device.empty()) {
        std::string name = path.filename().string();
        for (const std::string_view suffix : {".midi.csv", ".csv"}) {
            if (ends_with(name, suffix)) {
                name.resize(name.size() - suffix.size());
                break;
            }
        }
        value.preset.name = name;
        value.preset.device = name;
    }
    return value;
}

/// Imports the mapping files of a folder in the order of their names.
Result<std::vector<RekordboxFileImport>> import_rekordbox_folder(const std::filesystem::path& folder,
                                                                 const RekordboxImportOptions& options) {
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        return fail(ErrorCode::not_found, "The folder " + folder.string() + " does not exist.");
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.is_regular_file(error) && ends_with(entry.path().filename().string(), ".midi.csv")) {
            files.push_back(entry.path());
        }
    }
    if (error) {
        return fail(ErrorCode::io, "Cannot list the folder " + folder.string() + ".");
    }
    std::sort(files.begin(), files.end());
    std::vector<RekordboxFileImport> out;
    out.reserve(files.size());
    for (auto& file : files) {
        auto result = import_rekordbox_file(file, options);
        out.push_back({std::move(file), std::move(result)});
    }
    return out;
}

}  // namespace dc::control

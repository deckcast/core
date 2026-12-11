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
    col_option = 13,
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

/// What the importer does with the rows of a type.
enum class Use : std::uint8_t {
    unknown,  ///< The type is not known: the row gets a note.
    ignore,   ///< A setting of the device, not a control: the importer skips it with no note.
    input,    ///< A control: a binding, and a light for an output message.
    light,    ///< Only an output: a light.
};

/// How the type of a row becomes a control.
struct Shape {
    Use use{Use::unknown};                  ///< What the importer does with the row.
    Encoding encoding{Encoding::absolute};  ///< The encoding of a CC or pitch bend.
    bool notes{false};                      ///< A note is a button.
    bool high_resolution{false};            ///< A 14-bit control change, or a 14-bit output.
};

/// Gives the shape of a row type.
Shape shape_of(std::string_view type, const RekordboxImportOptions& options) noexcept {
    if (type == "KnobSliderHiRes") {
        return {Use::input, Encoding::absolute, false, true};
    }
    if (type == "KnobSlider" || type == "Slider" || type == "RotaryAsKnob" || type == "JogRotateAbsPos") {
        return {Use::input, Encoding::absolute, false, false};
    }
    if (type == "Value" || type == "RawValue") {
        return {Use::input, Encoding::absolute, true, false};
    }
    if (type == "Rotary") {
        return {Use::input, options.rotary, false, false};
    }
    if (type == "JogRotate" || type == "JogScratch" || type == "Difference") {
        return {Use::input, options.jog, false, false};
    }
    if (type == "Button" || type == "JogTouch" || ends_with(type, "Pad")) {
        return {Use::input, Encoding::button, true, false};
    }
    if (type == "Indicator" || type == "JogIndicator") {
        return {Use::light, Encoding::absolute, true, false};
    }
    if (type == "IndicatorHiRes" || type == "JogIndicatorHiRes") {
        return {Use::light, Encoding::absolute, true, true};
    }
    if (type == "Parameter") {
        return {Use::ignore, Encoding::absolute, false, false};
    }
    return {};
}

/// Gives the control of an input message, or nothing when the shape cannot use it.
std::optional<ControlId> input_control(const Message& m, const Shape& shape) noexcept {
    const int kind = m.status >> 4;
    const auto channel = static_cast<std::uint8_t>(m.status & 0x0F);
    if (kind == 0x8 || kind == 0x9) {
        if (!shape.notes) {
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
    if (kind == 0xE && shape.encoding == Encoding::absolute && !shape.notes) {
        return ControlId{ControlKind::pitch_bend, channel, 0};
    }
    return std::nullopt;
}

/// One message of a row for one deck.
struct DeckMessage {
    Message message;  ///< The MIDI message, with the channel of the deck.
    int target{-1};   ///< The deck (0 to 3), or -1 when the row has no deck columns.
};

/// Gives the messages of the input or the output of a row. A deck column has a channel (0 to 15)
/// for the main message, or a message of its own. When no deck column has a value, the main
/// message is for target -1. bad becomes true for a value that the importer cannot read.
std::vector<DeckMessage> row_messages(const std::vector<std::string>& row, std::size_t main, std::size_t first_deck,
                                      bool& bad) {
    std::vector<DeckMessage> out;
    bad = false;
    const auto cell = [&row](std::size_t i) { return i < row.size() ? std::string_view(row[i]) : std::string_view(); };
    std::optional<Message> message;
    if (!cell(main).empty()) {
        message = parse_message(cell(main));
        bad = !message;
    }
    for (std::size_t d = 0; d < deck_count; ++d) {
        const auto value = cell(first_deck + d);
        if (value.empty()) {
            continue;
        }
        if (const auto own = parse_message(value)) {
            out.push_back({*own, static_cast<int>(d)});
            continue;
        }
        const int channel = parse_channel(value);
        if (channel < 0 || !message) {
            bad = true;
            continue;
        }
        const auto status = static_cast<std::uint8_t>((message->status & 0xF0) | channel);
        out.push_back({Message{status, message->data}, static_cast<int>(d)});
    }
    if (out.empty() && message) {
        out.push_back({*message, -1});
    }
    return out;
}

/// Reads an option of a row, for example "Max=72" in "RO;Min=1;Max=72". Gives -1 when the row has
/// no such option.
int option_value(std::string_view options, std::string_view key) noexcept {
    std::size_t start = 0;
    while (start <= options.size()) {
        const auto end = options.find(';', start);
        const auto item =
            trim(options.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
        if (item.size() > key.size() && item.substr(0, key.size()) == key && item[key.size()] == '=') {
            int value = 0;
            for (const char c : item.substr(key.size() + 1)) {
                if (c < '0' || c > '9' || value > 100000) {
                    return -1;
                }
                value = value * 10 + (c - '0');
            }
            return value;
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return -1;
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
            const bool has_message = std::any_of(row.begin() + std::min<std::ptrdiff_t>(col_input, std::ssize(row)),
                                                 row.end(), [](const std::string& v) { return !v.empty(); });
            if (has_message) {
                out.notes.push_back(label + ": the row has no name.");
            }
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
        if (shape.use == Use::ignore) {
            continue;
        }
        if (shape.use == Use::unknown) {
            out.notes.push_back(label + ": the type " + type + " is not supported.");
            continue;
        }
        bool bad = false;
        if (shape.use == Use::input) {
            const auto inputs = row_messages(row, col_input, col_input_deck, bad);
            if (bad) {
                out.notes.push_back(label + ": an input value is not a MIDI message or a channel from 0 to 15.");
            }
            for (const auto& [message, target] : inputs) {
                const auto control = input_control(message, shape);
                if (!control) {
                    out.notes.push_back(label + ": an input message does not fit the type " + type + ".");
                    break;
                }
                const bool used = std::any_of(out.preset.bindings.begin(), out.preset.bindings.end(),
                                              [&](const Binding& b) { return overlaps(b.control, *control); });
                if (used) {
                    out.notes.push_back(label + ": another row already uses its control on channel " +
                                        std::to_string(control->channel + 1) + ".");
                    continue;
                }
                Binding binding;
                binding.action = action;
                binding.target = target;
                binding.control = *control;
                binding.encoding = control->kind == ControlKind::note ? Encoding::button : shape.encoding;
                out.preset.bindings.push_back(std::move(binding));
            }
        }
        const auto outputs = row_messages(row, col_output, col_output_deck, bad);
        if (bad) {
            out.notes.push_back(label + ": an output value is not a MIDI message or a channel from 0 to 15.");
        }
        if (!outputs.empty() && shape.use == Use::light && shape.high_resolution) {
            out.notes.push_back(label + ": 14-bit outputs are not supported.");
            continue;
        }
        const int min = option_value(get(col_option), "Min");
        const int max = option_value(get(col_option), "Max");
        for (const auto& [message, target] : outputs) {
            const int kind = message.status >> 4;
            if (kind != 0x8 && kind != 0x9 && kind != 0xB) {
                out.notes.push_back(label + ": an output message is not a note or a CC.");
                break;
            }
            Light light;
            light.action = action;
            light.target = target;
            light.control = {kind == 0xB ? ControlKind::cc : ControlKind::note,
                             static_cast<std::uint8_t>(message.status & 0x0F), message.data};
            if (min >= 0 || max >= 0) {
                light.scaled = true;
                light.off = static_cast<std::uint8_t>(std::clamp(min < 0 ? 0 : min, 0, 127));
                light.on = static_cast<std::uint8_t>(std::clamp(max < 0 ? 127 : max, 0, 127));
            }
            out.preset.lights.push_back(std::move(light));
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

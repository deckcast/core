// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/client/screen_message.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace dc::client {

namespace {

using nlohmann::json;

/// The longest address, name or message text.
constexpr usize max_text = 4000;
/// The most lines of a song, and the most words of a line.
constexpr usize max_lines = 5000;
constexpr usize max_words = 200;
/// The most guests that a question counts.
constexpr u32 max_guests = 1'000'000;
/// The most problems in a state.
constexpr usize max_errors = 16;

/// The names of the places, in the order of MediaPlace.
constexpr std::array<const char*, 3> place_names{"stream", "program", "screen"};
/// The protocols that a screen opens.
constexpr std::array<std::string_view, 5> protocols{"udp", "rtp", "srt", "http", "https"};

/// Calls one function of a list, by the type of a value.
template <class... Functions>
struct Overloaded : Functions... {
    using Functions::operator()...;
};
/// Takes the types from the functions.
template <class... Functions>
Overloaded(Functions...) -> Overloaded<Functions...>;

/// Reads the members of an object. After the first member that is not correct, correct is false.
class Members {
public:
    /// Reads from a value, which can be of a wrong type.
    explicit Members(const json& object) : object_(object), correct(object.is_object()) {}

    /// Gives a member, or null.
    const json& get(const char* name) const {
        static const json null;
        const auto it = object_.is_object() ? object_.find(name) : object_.end();
        return it == object_.end() ? null : *it;
    }

    /// Reads a text. An absent one is empty.
    std::string text(const char* name) {
        const json& value = get(name);
        const auto* found = value.get_ptr<const std::string*>();
        require((value.is_null() || found != nullptr) && (found == nullptr || found->size() <= max_text));
        return correct && found != nullptr ? *found : std::string();
    }

    /// Reads a number from lowest to highest. An absent one gets a default value.
    f64 number(const char* name, f64 lowest, f64 highest, f64 absent = 0.0) {
        const json& value = get(name);
        if (value.is_null()) {
            return absent;
        }
        const f64 out = value.is_number() ? value.get<f64>() : NAN;
        require(out >= lowest && out <= highest);  // False for NAN.
        return correct ? out : absent;
    }

    /// Reads a whole number that is not negative.
    template <class Whole>
    Whole count(const char* name) {
        const json& value = get(name);
        const bool usable = value.is_number_integer() && value >= 0;
        require(usable || value.is_null());
        return usable ? value.get<Whole>() : Whole{0};
    }

    /// Reads an array with a limit for its size. An absent one is empty.
    const json& array(const char* name, usize longest) {
        static const json empty = json::array();
        const json& value = get(name);
        require(value.is_null() || (value.is_array() && value.size() <= longest));
        return correct && value.is_array() ? value : empty;
    }

    /// Notes a mistake when the condition is false.
    void require(bool condition) noexcept { correct = correct && condition; }

private:
    const json& object_;

public:
    bool correct;  ///< No mistake yet.
};

/// Writes the text of a value.
std::string text_of(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// Writes a video or a file.
json write_media(const ScreenMedia& media) {
    return {{place_names[static_cast<usize>(media.place)], media.value}};
}

/// Reads a video or a file, and refuses the ones that a screen must not open.
ScreenMedia read_media(const json& value, bool& correct) {
    Members m(value);
    ScreenMedia media;
    for (usize i = 0; i < place_names.size(); ++i) {
        if (!m.get(place_names[i]).is_null()) {
            media = {static_cast<MediaPlace>(i), m.text(place_names[i])};
        }
    }
    correct = correct && m.correct && is_permitted(media);
    return media;
}

/// Writes the lyrics: for each line its end, and then its words as pairs of a time and a text.
json write_lines(const std::vector<ScreenLyricLine>& lines) {
    json out = json::array();
    for (const ScreenLyricLine& line : lines) {
        json words = json::array();
        for (const ScreenWord& word : line.words) {
            words.push_back({word.start, word.text});
        }
        out.push_back({{"end", line.end}, {"words", std::move(words)}});
    }
    return out;
}

/// Reads the lyrics. The display searches in them, so the times must go up.
std::vector<ScreenLyricLine> read_lines(Members& content) {
    std::vector<ScreenLyricLine> lines;
    f64 last = 0.0;
    const auto next_time = [&](const json& value) {
        const f64 time = value.is_number() ? value.get<f64>() : NAN;
        content.require(time >= last && time < 1e6);
        return last = content.correct ? time : last;
    };
    for (const json& item : content.array("lines", max_lines)) {
        Members line(item);
        ScreenLyricLine out;
        for (const json& word : line.array("words", max_words)) {
            const bool usable = word.is_array() && word.size() == 2 && word[1].is_string();
            content.require(usable && word[1].get_ref<const std::string&>().size() <= max_text);
            if (!content.correct) {
                return {};
            }
            out.words.push_back({word[1].get<std::string>(), next_time(word[0])});
        }
        out.end = next_time(line.get("end"));
        content.require(line.correct);
        lines.push_back(std::move(out));
    }
    return lines;
}

/// Writes a question. An absent right answer tells that it is a secret.
json write_question(const QuestionContent& c) {
    json out{{"kind", "question"},   {"title", c.title},    {"text", c.text},
             {"choices", c.choices}, {"opens", c.opens_ns}, {"closes", c.closes_ns}};
    if (c.right) {
        out["right"] = *c.right;
        out["counts"] = c.counts;
    }
    return out;
}

/// Writes a content with its kind.
json write_content(const ZoneContent& content) {
    return std::visit(
        Overloaded{[](const VideoContent& c) {
                       json out{{"kind", "video"}, {"video", write_media(c.video)}};
                       if (c.backup) {
                           out["backup"] = write_media(*c.backup);
                       }
                       return out;
                   },
                   [](const SongFileContent& c) { return json{{"kind", "song-file"}, {"file", write_media(c.file)}}; },
                   [](const LyricsContent& c) { return json{{"kind", "lyrics"}, {"lines", write_lines(c.lines)}}; },
                   [](const TextContent& c) { return json{{"kind", "text"}, {"title", c.title}, {"text", c.text}}; },
                   [](const QuestionContent& c) { return write_question(c); }},
        content);
}

/// Reads a question. The right answer must be one of the answers.
QuestionContent read_question(Members& m) {
    QuestionContent c;
    c.title = m.text("title");
    c.text = m.text("text");
    for (const json& choice : m.array("choices", max_choices)) {
        const auto* text = choice.get_ptr<const std::string*>();
        m.require(text != nullptr && text->size() <= max_text);
        c.choices.push_back(m.correct ? *text : std::string());
    }
    c.opens_ns = m.count<s64>("opens");
    c.closes_ns = m.count<s64>("closes");
    if (!m.get("right").is_null()) {
        c.right = static_cast<u32>(m.number("right", 0, max_choices));
        m.require(*c.right < c.choices.size());
    }
    for (const json& count : m.array("counts", max_choices)) {
        const bool usable = count.is_number_integer() && count >= 0 && count <= max_guests;
        m.require(usable);
        c.counts.push_back(usable ? count.get<u32>() : 0U);
    }
    return c;
}

/// Reads a content. Gives no value for a kind that this version does not know.
std::optional<ZoneContent> read_content(const json& value, bool& correct) {
    Members m(value);
    const std::string kind = m.text("kind");
    std::optional<ZoneContent> out;
    if (kind == "video") {
        VideoContent c{read_media(m.get("video"), m.correct), std::nullopt};
        if (!m.get("backup").is_null()) {
            c.backup = read_media(m.get("backup"), m.correct);
        }
        out = std::move(c);
    } else if (kind == "song-file") {
        out = SongFileContent{read_media(m.get("file"), m.correct)};
    } else if (kind == "lyrics") {
        out = LyricsContent{read_lines(m)};
    } else if (kind == "text") {
        TextContent c;
        c.title = m.text("title");
        c.text = m.text("text");
        out = std::move(c);
    } else if (kind == "question") {
        out = read_question(m);
    }
    correct = correct && m.correct;
    return out;
}

/// Writes a place. The names are in the message only when the value is not the default one.
json write_place(const ZonePlace& p) {
    json out{{"area", {p.area.x, p.area.y, p.area.width, p.area.height}}};
    if (p.anchor != ZoneAnchor::center) {
        out["anchor"] = to_string(p.anchor);
    }
    if (p.margin != 0.0) {
        out["margin"] = p.margin;
    }
    if (p.shape != 0.0) {
        out["shape"] = p.shape;
    }
    if (p.grow) {
        out["grow"] = true;
    }
    return out;
}

/// Reads a place. The area must be inside the screen.
ZonePlace read_place(Members& zone) {
    ZonePlace p;
    const json& area = zone.array("area", 4);
    zone.require(area.size() == 4 && std::ranges::all_of(area, [](const json& v) { return v.is_number(); }));
    if (zone.correct) {
        p.area = {area[0].get<f64>(), area[1].get<f64>(), area[2].get<f64>(), area[3].get<f64>()};
    }
    // 0.35 + 0.65 can be a little more than 1.
    constexpr f64 limit = 1.0 + 1e-6;
    zone.require(p.area.x >= 0.0 && p.area.y >= 0.0 && p.area.width > 0.0 && p.area.height > 0.0 &&
                 p.area.x + p.area.width <= limit && p.area.y + p.area.height <= limit);
    if (const std::string anchor = zone.text("anchor"); !anchor.empty()) {
        p.anchor = zone_anchor_from(anchor).value_or(ZoneAnchor::center);
    }
    p.margin = zone.number("margin", 0.0, 0.5);
    p.shape = zone.number("shape", 0.0, 100.0);
    p.grow = zone.get("grow") == true;
    return p;
}

/// Reads the zones of a layout.
ScreenLayout read_layout(Members& m) {
    ScreenLayout layout;
    layout.number = m.count<u64>("number");
    for (const json& item : m.array("zones", max_zones)) {
        Members zone(item);
        const ZonePlace place = read_place(zone);
        auto content = read_content(zone.get("content"), zone.correct);
        m.require(zone.correct);
        if (content) {
            layout.zones.push_back({place, std::move(*content)});
        }
    }
    for (const json& item : m.array("prepare", max_zones)) {
        layout.prepare.push_back(read_media(item, m.correct));
    }
    return layout;
}

/// Reads the time of the song.
SongTime read_song(Members& m) {
    SongTime song;
    song.position = m.number("position", -1e6, 1e6);
    song.at_ns = m.count<s64>("at");
    song.speed = m.number("speed", 0.0, 4.0);
    return song;
}

}  // namespace

/// Looks for the mark of a protocol.
std::optional<ScreenMedia> screen_media(std::string_view text) {
    ScreenMedia media{text.find("://") != std::string_view::npos ? MediaPlace::stream : MediaPlace::screen,
                      std::string(text)};
    return is_permitted(media) ? std::optional(std::move(media)) : std::nullopt;
}

/// Control characters are never permitted, because a value also goes into the log.
bool is_permitted(const ScreenMedia& media) {
    const std::string_view value = media.value;
    if (value.empty() || value.size() > max_text ||
        std::ranges::any_of(value, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; })) {
        return false;
    }
    if (media.place == MediaPlace::stream) {
        const usize mark = value.find("://");
        return mark != std::string_view::npos && mark + 3 < value.size() &&
               std::ranges::find(protocols, value.substr(0, mark)) != protocols.end();
    }
    // ":" is a drive or a second stream of a file on Windows. A file with a dot at its start is hidden.
    return value.find_first_of("/\\:") == std::string_view::npos && value.front() != '.';
}

/// Writes the zones.
std::string to_message(const ScreenLayout& layout) {
    json zones = json::array();
    for (const ScreenZone& zone : layout.zones) {
        json out = write_place(zone.place);
        out["content"] = write_content(zone.content);
        zones.push_back(std::move(out));
    }
    json out{{"type", "layout"}, {"number", layout.number}, {"zones", std::move(zones)}};
    for (const ScreenMedia& media : layout.prepare) {
        out["prepare"].push_back(write_media(media));
    }
    return text_of(out);
}

/// Writes the three values.
std::string to_message(const SongTime& song) {
    return text_of({{"type", "song"}, {"position", song.position}, {"at", song.at_ns}, {"speed", song.speed}});
}

/// Leaves out the values that the screen cannot measure.
std::string to_message(const ScreenState& state) {
    json out{{"type", "state"},
             {"layout", state.layout},
             {"version", state.version},
             {"width", state.width},
             {"height", state.height},
             {"fps", state.frames_per_second},
             {"skipped", state.frames_skipped},
             {"errors", state.errors}};
    if (state.temperature) {
        out["temperature"] = *state.temperature;
    }
    if (state.load) {
        out["load"] = *state.load;
    }
    return text_of(out);
}

/// Looks at the type first.
Result<ScreenMessage> read_screen_message(std::string_view message) {
    const json object = json::parse(message, nullptr, false);
    Members m(object);
    const std::string type = m.text("type");
    ScreenMessage out;
    if (type == "layout") {
        out = read_layout(m);
    } else if (type == "song") {
        out = read_song(m);
    }
    if (!m.correct) {
        return Error{ErrorCode::parse, "The message of the program is not correct."};
    }
    return out;
}

/// Reads all the values.
Result<ScreenState> read_screen_state(std::string_view message) {
    const json object = json::parse(message, nullptr, false);
    Members m(object);
    m.require(m.text("type") == "state");
    ScreenState state;
    state.layout = m.count<u64>("layout");
    state.version = m.text("version");
    state.width = static_cast<int>(m.number("width", 0, 100000));
    state.height = static_cast<int>(m.number("height", 0, 100000));
    state.frames_per_second = m.number("fps", 0, 10000);
    state.frames_skipped = m.count<u64>("skipped");
    if (!m.get("temperature").is_null()) {
        state.temperature = m.number("temperature", -100, 1000);
    }
    if (!m.get("load").is_null()) {
        state.load = m.number("load", 0, 1e6);
    }
    for (const json& error : m.array("errors", max_errors)) {
        const auto* text = error.get_ptr<const std::string*>();
        m.require(text != nullptr && text->size() <= max_text);
        if (m.correct) {
            state.errors.push_back(*text);
        }
    }
    if (!m.correct) {
        return Error{ErrorCode::parse, "The state of the screen is not correct."};
    }
    return state;
}

}  // namespace dc::client

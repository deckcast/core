// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/sacd/project_file.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::sacd {
namespace {

using json = nlohmann::json;

/// An empty JSON array, for fields that are missing.
const json& empty_array() {
    static const json empty = json::array();
    return empty;
}

/// Gives a field of an object without a copy, or an empty array when it is missing.
const json& field(const json& j, const char* key) {
    if (!j.is_object()) {
        return empty_array();
    }
    const auto it = j.find(key);
    return it == j.end() ? empty_array() : *it;
}

/// The names of the character sets in the file, in the order of CharacterSet.
constexpr std::array<std::string_view, 8> kCharsetNames{"none",   "ascii",      "latin1",       "japanese",
                                                        "korean", "chinese_gb", "chinese_big5", "latin1_escape"};
/// The names of the text types in the file, in the order of TextType.
constexpr std::array<std::string_view, 7> kTextNames{"title",    "performer", "songwriter", "composer",
                                                     "arranger", "message",   "extra"};
/// The names of the genre tables in the file, in the order of GenreTable.
constexpr std::array<std::string_view, 3> kGenreNames{"none", "general", "japanese"};
/// The names of the area kinds in the file, in the order of AreaKind.
constexpr std::array<std::string_view, 4> kAreaNames{"stereo", "stereo_extra", "five", "six"};
/// The names of the disc types in the file, in the order of DiscType.
constexpr std::array<std::string_view, 3> kDiscNames{"hybrid", "single_layer", "dual_layer"};
/// The names of the fade curves in the file, in the order of dsp::FadeCurve.
constexpr std::array<std::string_view, 4> kCurveNames{"linear", "equal_power", "logarithmic", "s_curve"};

/// Gives the name of an enum value from its table.
template <typename E, usize N>
std::string name_of(const std::array<std::string_view, N>& names, E value) {
    return std::string(names[static_cast<usize>(value)]);
}

/// Gives the enum value of a name from its table, or the fallback for an unknown name.
template <typename E, usize N>
E value_of(const std::array<std::string_view, N>& names, const json& j, const char* key, E fallback) {
    const std::string name = j.value(key, std::string());
    const auto it = std::find(names.begin(), names.end(), name);
    return it == names.end() ? fallback : static_cast<E>(it - names.begin());
}

/// Writes the text items of all channels.
json texts_json(const Texts& texts) {
    json out = json::array();
    for (const auto& channel : texts) {
        json items = json::array();
        for (const auto& t : channel) {
            json item{{"type", name_of(kTextNames, t.type)}, {"text", t.text}};
            if (t.phonetic) {
                item["phonetic"] = true;
            }
            items.push_back(std::move(item));
        }
        out.push_back(std::move(items));
    }
    return out;
}

/// Reads the text items of all channels.
Texts texts_of(const json& j) {
    Texts texts;
    if (!j.is_array()) {
        return texts;
    }
    for (const auto& channel : j) {
        std::vector<TextItem> items;
        if (channel.is_array()) {
            for (const auto& t : channel) {
                if (t.is_object()) {
                    items.push_back({value_of(kTextNames, t, "type", TextType::title), t.value("phonetic", false),
                                     t.value("text", std::string())});
                }
            }
        }
        texts.push_back(std::move(items));
    }
    return texts;
}

/// Writes a genre.
json genre_json(const Genre& g) {
    return json{{"table", name_of(kGenreNames, g.table)}, {"index", g.index}};
}

/// Reads a genre.
Genre genre_of(const json& j) {
    Genre g;
    if (j.is_object()) {
        g.table = value_of(kGenreNames, j, "table", GenreTable::none);
        g.index = j.value("index", u16{0});
    }
    return g;
}

/// Writes a date as [year, month, day].
json date_json(const Date& d) {
    return json::array({d.year, d.month, d.day});
}

/// Reads a date, or gives no date for a bad value.
Date date_of(const json& j) {
    if (!j.is_array() || j.size() != 3) {
        return {};
    }
    return {j[0].get<u16>(), j[1].get<u8>(), j[2].get<u8>()};
}

/// Writes a clip.
json clip_json(const Clip& c) {
    return json{{"id", c.id},
                {"file", c.file},
                {"source_start", c.source_start},
                {"length", c.length},
                {"gain_db", c.gain_db},
                {"fade_in", c.fade_in},
                {"fade_out", c.fade_out},
                {"curve", name_of(kCurveNames, c.curve)}};
}

/// Reads a clip.
Clip clip_of(const json& j) {
    Clip c;
    if (!j.is_object()) {
        return c;
    }
    c.id = j.value("id", u64{0});
    c.file = j.value("file", std::string());
    c.source_start = j.value("source_start", u64{0});
    c.length = j.value("length", u64{0});
    c.gain_db = j.value("gain_db", 0.0F);
    c.fade_in = j.value("fade_in", u64{0});
    c.fade_out = j.value("fade_out", u64{0});
    c.curve = value_of(kCurveNames, j, "curve", dsp::FadeCurve::equal_power);
    return c;
}

/// Writes a track.
json track_json(const Track& t) {
    return json{{"id", t.id},
                {"start", t.start},
                {"length", t.length},
                {"indexes", t.indexes},
                {"isrc", t.isrc},
                {"genre", genre_json(t.genre)},
                {"groups", json::array({t.groups.front, t.groups.surround, t.groups.center, t.groups.lfe})},
                {"texts", texts_json(t.texts)}};
}

/// Reads a track.
Track track_of(const json& j) {
    Track t;
    if (!j.is_object()) {
        return t;
    }
    t.id = j.value("id", u64{0});
    t.start = j.value("start", u64{0});
    t.length = j.value("length", u64{0});
    for (const auto& i : field(j, "indexes")) {
        t.indexes.push_back(i.get<u64>());
    }
    t.isrc = j.value("isrc", std::string());
    t.genre = genre_of(field(j, "genre"));
    if (const auto& g = field(j, "groups"); g.is_array() && g.size() == 4) {
        t.groups = {g[0].get<bool>(), g[1].get<bool>(), g[2].get<bool>(), g[3].get<bool>()};
    }
    t.texts = texts_of(field(j, "texts"));
    return t;
}

/// Writes an area.
json area_json(const Area& a) {
    json clips = json::array();
    for (const auto& c : a.clips) {
        clips.push_back(clip_json(c));
    }
    json tracks = json::array();
    for (const auto& t : a.tracks) {
        tracks.push_back(track_json(t));
    }
    return json{{"kind", name_of(kAreaNames, a.kind)},
                {"clips", std::move(clips)},
                {"tracks", std::move(tracks)},
                {"texts", texts_json(a.texts)},
                {"disallow_digital_copy", a.disallow_digital_copy}};
}

/// Reads an area.
Area area_of(const json& j) {
    Area a;
    if (!j.is_object()) {
        return a;
    }
    a.kind = value_of(kAreaNames, j, "kind", AreaKind::stereo);
    for (const auto& c : field(j, "clips")) {
        a.clips.push_back(clip_of(c));
    }
    for (const auto& t : field(j, "tracks")) {
        a.tracks.push_back(track_of(t));
    }
    a.texts = texts_of(field(j, "texts"));
    a.disallow_digital_copy = j.value("disallow_digital_copy", false);
    return a;
}

/// Writes a disc.
json disc_json(const Disc& d) {
    json j{{"id", d.id},
           {"number", d.number},
           {"type", name_of(kDiscNames, d.type)},
           {"catalog", d.catalog},
           {"image_name", d.image_name},
           {"track_offset", d.track_offset},
           {"genre", genre_json(d.genre)},
           {"date", date_json(d.date)},
           {"texts", texts_json(d.texts)},
           {"cd_text_channel", d.cd_text_channel}};
    if (d.stereo) {
        j["stereo"] = area_json(*d.stereo);
    }
    if (d.multichannel) {
        j["multichannel"] = area_json(*d.multichannel);
    }
    return j;
}

/// Reads a disc.
Disc disc_of(const json& j) {
    Disc d;
    if (!j.is_object()) {
        return d;
    }
    d.id = j.value("id", u64{0});
    d.number = j.value("number", u16{1});
    d.type = value_of(kDiscNames, j, "type", DiscType::hybrid);
    d.catalog = j.value("catalog", std::string());
    d.image_name = j.value("image_name", std::string());
    d.track_offset = j.value("track_offset", u32{0});
    d.genre = genre_of(field(j, "genre"));
    d.date = date_of(field(j, "date"));
    d.texts = texts_of(field(j, "texts"));
    d.cd_text_channel = j.value("cd_text_channel", u8{0});
    if (j.contains("stereo")) {
        d.stereo = area_of(j["stereo"]);
    }
    if (j.contains("multichannel")) {
        d.multichannel = area_of(j["multichannel"]);
    }
    return d;
}

/// Gives the largest id in an area.
u64 largest_id(const Area& a) {
    u64 top = 0;
    for (const auto& c : a.clips) {
        top = std::max(top, c.id);
    }
    for (const auto& t : a.tracks) {
        top = std::max(top, t.id);
    }
    return top;
}

}  // namespace

/// Writes the album fields, the text channels and the discs.
std::string project_to_json(const Project& project) {
    json channels = json::array();
    for (const auto& c : project.channels) {
        channels.push_back(json{{"charset", name_of(kCharsetNames, c.charset)}, {"language", c.language}});
    }
    json discs = json::array();
    for (const auto& d : project.discs) {
        discs.push_back(disc_json(d));
    }
    const json root{{"format", kProjectFormat},           {"version", kProjectVersion},
                    {"set_size", project.set_size},       {"catalog", project.catalog},
                    {"genre", genre_json(project.genre)}, {"date", date_json(project.date)},
                    {"channels", std::move(channels)},    {"texts", texts_json(project.texts)},
                    {"discs", std::move(discs)},          {"next_id", project.next_id}};
    return root.dump(2) + "\n";
}

/// Parses the JSON, checks the format and the version, and reads the fields.
Result<Project> project_from_json(std::string_view text) {
    try {
        const json root = json::parse(text);
        if (!root.is_object() || root.value("format", std::string()) != kProjectFormat) {
            return fail(ErrorCode::parse, "The file is not an SACD project of DeckCast.");
        }
        if (root.value("version", 0) > kProjectVersion) {
            return fail(ErrorCode::unsupported, "The SACD project was made by a newer version.");
        }
        Project p;
        p.set_size = root.value("set_size", u16{1});
        p.catalog = root.value("catalog", std::string());
        p.genre = genre_of(field(root, "genre"));
        p.date = date_of(field(root, "date"));
        for (const auto& c : field(root, "channels")) {
            if (c.is_object()) {
                p.channels.push_back(
                    {value_of(kCharsetNames, c, "charset", CharacterSet::latin1), c.value("language", std::string())});
            }
        }
        p.texts = texts_of(field(root, "texts"));
        u64 top = 0;
        for (const auto& d : field(root, "discs")) {
            Disc disc = disc_of(d);
            top = std::max(top, disc.id);
            if (disc.stereo) {
                top = std::max(top, largest_id(*disc.stereo));
            }
            if (disc.multichannel) {
                top = std::max(top, largest_id(*disc.multichannel));
            }
            p.discs.push_back(std::move(disc));
        }
        p.next_id = std::max(root.value("next_id", u64{1}), top + 1);
        return p;
    } catch (const json::exception& e) {
        return fail(ErrorCode::parse, std::string("The SACD project file is not valid: ") + e.what());
    }
}

/// Writes a temporary file, then renames it over the file.
Result<void> write_project(const std::filesystem::path& file, const Project& project) {
    if (!write_file_atomic(file, project_to_json(project))) {
        return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(file) + "\".");
    }
    return {};
}

/// Reads the file and parses it.
Result<Project> read_project(const std::filesystem::path& file) {
    const auto text = read_text_file(file);
    if (!text) {
        return fail(ErrorCode::io, "Cannot open \"" + path_to_utf8(file) + "\".");
    }
    return project_from_json(text.value());
}

}  // namespace dc::sacd

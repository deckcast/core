// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/mastering/timeline_project.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace dc::mastering {

namespace {

using json = nlohmann::json;

/// The identifiers of the fade shapes in the project file, in the order of FadeShape.
constexpr std::array<std::string_view, 5> shape_ids{"linear", "fast", "slow", "smooth", "sharp"};

/// Gives the identifier of a fade shape.
std::string shape_id(FadeShape shape) {
    return std::string(shape_ids[static_cast<usize>(shape)]);
}

/// Gives the fade shape of an identifier. Unknown text gives linear.
FadeShape shape_of(const std::string& id) {
    for (usize i = 0; i < shape_ids.size(); ++i) {
        if (shape_ids[i] == id) {
            return static_cast<FadeShape>(i);
        }
    }
    return FadeShape::linear;
}

/// Gives the JSON of a fade.
json fade_json(const Fade& f) {
    return json{{"shape", shape_id(f.shape)}, {"length", f.length}};
}

/// Reads a fade.
Fade fade_of(const json& j) {
    Fade f;
    f.shape = shape_of(j.value("shape", std::string("linear")));
    f.length = j.value("length", s64{0});
    return f;
}

/// Gives the JSON of an envelope.
json envelope_json(const std::vector<EnvelopePoint>& points) {
    json a = json::array();
    for (const auto& p : points) {
        a.push_back(json::array({p.offset, p.value}));
    }
    return a;
}

/// Reads an envelope.
std::vector<EnvelopePoint> envelope_of(const json& j) {
    std::vector<EnvelopePoint> out;
    if (!j.is_array()) {
        return out;
    }
    for (const auto& p : j) {
        if (p.is_array() && p.size() == 2) {
            out.push_back({p[0].get<s64>(), p[1].get<f64>()});
        }
    }
    return out;
}

/// Gives the JSON of the text and flags of a track.
json track_data_json(const TrackData& d) {
    return json{{"title", d.title},       {"performer", d.performer},       {"songwriter", d.songwriter},
                {"composer", d.composer}, {"arranger", d.arranger},         {"message", d.message},
                {"isrc", d.isrc},         {"pre_emphasis", d.pre_emphasis}, {"copy_permitted", d.copy_permitted}};
}

/// Reads the text and flags of a track.
TrackData track_data_of(const json& j) {
    TrackData d;
    d.title = j.value("title", std::string());
    d.performer = j.value("performer", std::string());
    d.songwriter = j.value("songwriter", std::string());
    d.composer = j.value("composer", std::string());
    d.arranger = j.value("arranger", std::string());
    d.message = j.value("message", std::string());
    d.isrc = j.value("isrc", std::string());
    d.pre_emphasis = j.value("pre_emphasis", false);
    d.copy_permitted = j.value("copy_permitted", false);
    return d;
}

/// Gives the value of a REM line with a key, or empty.
std::string rem_value(const std::vector<formats::CueRem>& rems, std::string_view key) {
    for (const auto& r : rems) {
        if (r.key == key) {
            return r.value;
        }
    }
    return {};
}

/// One piece of a file on the timeline: from a sector of the file, at a sector of the timeline.
struct Piece {
    s64 from{0};  ///< The first sector of the file.
    s64 at{0};    ///< The sector of the timeline.
};

/// Gives the timeline sector of a sector of a file: in the last piece that starts at or before it.
s64 map_position(const std::vector<Piece>& pieces, s64 sector) {
    const Piece* use = &pieces.front();
    for (const auto& p : pieces) {
        if (p.from <= sector) {
            use = &p;
        }
    }
    return use->at + (sector - use->from);
}

}  // namespace

/// Writes each list of the state into a JSON object.
std::string timeline_to_json(const TimelineState& s) {
    json root;
    root["format"] = timeline_project_format;
    root["version"] = timeline_project_version;
    root["next_id"] = s.next_id;
    json media = json::array();
    for (const auto& m : s.media) {
        media.push_back(
            {{"id", m.id}, {"path", m.path}, {"name", m.name}, {"samples", m.samples}, {"channels", m.channels}});
    }
    root["media"] = media;
    json events = json::array();
    for (const auto& e : s.events) {
        json fx = json::array();
        for (const auto& f : e.effects) {
            json params = json::object();
            for (const auto& [id, value] : f.params) {
                params[id] = value;
            }
            fx.push_back({{"kind", f.kind}, {"params", params}, {"bypass", f.bypass}});
        }
        events.push_back({{"id", e.id},
                          {"media", e.media},
                          {"layer", e.layer},
                          {"start", e.start},
                          {"length", e.length},
                          {"offset", e.offset},
                          {"gain_db", e.gain_db},
                          {"mute", e.mute},
                          {"fade_in", fade_json(e.fade_in)},
                          {"fade_out", fade_json(e.fade_out)},
                          {"volume", envelope_json(e.volume)},
                          {"pan", envelope_json(e.pan)},
                          {"effects", fx}});
    }
    root["events"] = events;
    json tracks = json::array();
    for (const auto& t : s.tracks) {
        tracks.push_back(
            {{"id", t.id}, {"position", t.position}, {"pause", t.pause}, {"data", track_data_json(t.data)}});
    }
    root["tracks"] = tracks;
    json indexes = json::array();
    for (const auto& i : s.indexes) {
        indexes.push_back({{"id", i.id}, {"position", i.position}});
    }
    root["indexes"] = indexes;
    const auto& d = s.disc;
    root["disc"] = {{"title", d.title},
                    {"performer", d.performer},
                    {"songwriter", d.songwriter},
                    {"composer", d.composer},
                    {"arranger", d.arranger},
                    {"message", d.message},
                    {"upc", d.upc},
                    {"cd_text", d.cd_text},
                    {"cd_minutes", d.cd_minutes},
                    {"default_pause", d.default_pause},
                    {"auto_tracks", d.auto_tracks}};
    return root.dump(2) + "\n";
}

/// Parses the JSON, reads each list with defaults for missing fields, and checks the state.
Result<TimelineState> timeline_from_json(std::string_view text) {
    TimelineState s;
    try {
        const json root = json::parse(text);
        if (!root.is_object() || root.value("format", std::string()) != timeline_project_format) {
            return fail(ErrorCode::parse, "The file is not a DeckCast CD project.");
        }
        if (root.value("version", 0) > timeline_project_version) {
            return fail(ErrorCode::unsupported, "The project was saved by a newer version. Update the program.");
        }
        s.next_id = root.value("next_id", u64{1});
        for (const auto& m : root.value("media", json::array())) {
            Media x;
            x.id = m.value("id", u64{0});
            x.path = m.value("path", std::string());
            x.name = m.value("name", std::string());
            x.samples = m.value("samples", s64{0});
            x.channels = m.value("channels", u16{2});
            s.media.push_back(std::move(x));
        }
        for (const auto& e : root.value("events", json::array())) {
            Event x;
            x.id = e.value("id", u64{0});
            x.media = e.value("media", u64{0});
            x.layer = e.value("layer", s32{0});
            x.start = e.value("start", s64{0});
            x.length = e.value("length", s64{0});
            x.offset = e.value("offset", s64{0});
            x.gain_db = e.value("gain_db", 0.0);
            x.mute = e.value("mute", false);
            x.fade_in = fade_of(e.value("fade_in", json::object()));
            x.fade_out = fade_of(e.value("fade_out", json::object()));
            x.volume = envelope_of(e.value("volume", json::array()));
            x.pan = envelope_of(e.value("pan", json::array()));
            for (const auto& f : e.value("effects", json::array())) {
                EventEffect fx;
                fx.kind = f.value("kind", std::string());
                fx.bypass = f.value("bypass", false);
                const json params = f.value("params", json::object());
                for (const auto& [id, value] : params.items()) {
                    fx.params.emplace_back(id, value.get<f32>());
                }
                x.effects.push_back(std::move(fx));
            }
            s.events.push_back(std::move(x));
        }
        for (const auto& t : root.value("tracks", json::array())) {
            TrackMarker x;
            x.id = t.value("id", u64{0});
            x.position = t.value("position", s64{0});
            x.pause = t.value("pause", default_pause_sectors);
            x.data = track_data_of(t.value("data", json::object()));
            s.tracks.push_back(std::move(x));
        }
        for (const auto& i : root.value("indexes", json::array())) {
            s.indexes.push_back(IndexMarker{i.value("id", u64{0}), i.value("position", s64{0})});
        }
        const json d = root.value("disc", json::object());
        s.disc.title = d.value("title", std::string());
        s.disc.performer = d.value("performer", std::string());
        s.disc.songwriter = d.value("songwriter", std::string());
        s.disc.composer = d.value("composer", std::string());
        s.disc.arranger = d.value("arranger", std::string());
        s.disc.message = d.value("message", std::string());
        s.disc.upc = d.value("upc", std::string());
        s.disc.cd_text = d.value("cd_text", true);
        s.disc.cd_minutes = d.value("cd_minutes", s32{74});
        s.disc.default_pause = d.value("default_pause", default_pause_sectors);
        s.disc.auto_tracks = d.value("auto_tracks", true);
    } catch (const json::exception& e) {
        return fail(ErrorCode::parse, std::string("The project file is damaged: ") + e.what());
    }
    auto t = Timeline::from_state(std::move(s));
    if (!t.ok()) {
        return t.error();
    }
    return t.value().state();
}

/// Writes the JSON to a temporary file and renames it over the target.
Result<void> write_timeline_project(const std::filesystem::path& file, const TimelineState& state) {
    const std::string text = timeline_to_json(state);
    auto tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) {
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(file) + "\".");
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return fail(ErrorCode::io, "Cannot write \"" + path_to_utf8(file) + "\".");
    }
    return {};
}

/// Reads the file and parses it.
Result<TimelineState> read_timeline_project(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open \"" + path_to_utf8(file) + "\".");
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return timeline_from_json(text);
}

/// Places the files, cuts them at each PREGAP, then sets the markers from the INDEX lines.
Result<TimelineState> timeline_from_cue(const formats::CueSheet& sheet, std::span<const Media> files) {
    if (files.size() != sheet.files.size()) {
        return fail(ErrorCode::invalid_argument, "Give one media entry for each FILE of the CUE sheet.");
    }
    TimelineState s;
    std::vector<u64> media_ids;
    for (const auto& m : files) {
        Media x = m;
        x.id = s.next_id++;
        media_ids.push_back(x.id);
        s.media.push_back(std::move(x));
    }
    // The tracks in sheet order, with the file of each.
    struct Ref {
        const formats::CueTrack* track;  ///< The track.
        usize file;                      ///< The FILE block of the track.
    };
    std::vector<Ref> tracks;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        for (const auto& t : sheet.files[f].tracks) {
            if (t.type != "AUDIO") {
                return fail(ErrorCode::unsupported, "Track " + std::to_string(t.number) +
                                                        " is a data track. CD mastering takes audio tracks only.");
            }
            tracks.push_back({&t, f});
        }
    }
    if (tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "The CUE sheet has no tracks.");
    }
    /// Finds an INDEX line of a track, with the FILE block that it is in.
    const auto find_index = [](const Ref& r, int number) -> std::optional<std::pair<usize, s64>> {
        for (const auto& x : r.track->indexes) {
            if (x.number == number) {
                return std::make_pair(x.file.value_or(r.file), static_cast<s64>(x.frames));
            }
        }
        return std::nullopt;
    };
    // Pass 1: the cuts of each file (sector of the file, sectors of silence), from the PREGAP lines.
    std::vector<std::vector<std::pair<s64, s64>>> cuts(sheet.files.size());
    for (usize i = 1; i < tracks.size(); ++i) {
        const auto gap = tracks[i].track->pregap.value_or(0);
        const auto i1 = find_index(tracks[i], 1);
        if (gap > 0 && i1) {
            cuts[i1->first].push_back({i1->second, static_cast<s64>(gap)});
        }
    }
    // Place each file after the file before it, cut at each pregap.
    std::vector<std::vector<Piece>> pieces(sheet.files.size());
    s64 cursor = 0;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        const s64 length = sector_ceil(files[f].samples);
        if (length <= 0) {
            return fail(ErrorCode::invalid_argument, "The file \"" + sheet.files[f].path + "\" has no audio.");
        }
        auto& c = cuts[f];
        std::sort(c.begin(), c.end());
        Piece piece{0, cursor};
        for (const auto& [at, gap] : c) {
            if (at > length) {
                return fail(ErrorCode::invalid_argument,
                            "An INDEX is after the end of \"" + sheet.files[f].path + "\".");
            }
            pieces[f].push_back(piece);
            piece = Piece{at, piece.at + (at - piece.from) + gap};
        }
        pieces[f].push_back(piece);
        for (usize p = 0; p < pieces[f].size(); ++p) {
            const s64 from = pieces[f][p].from;
            const s64 to = p + 1 < pieces[f].size() ? pieces[f][p + 1].from : length;
            if (to <= from) {
                continue;
            }
            Event e;
            e.id = s.next_id++;
            e.media = media_ids[f];
            e.start = pieces[f][p].at;
            e.length = to - from;
            e.offset = sector_to_samples(from);
            s.events.push_back(std::move(e));
        }
        cursor = piece.at + (length - piece.from);
    }
    // Pass 2: the markers.
    for (usize i = 0; i < tracks.size(); ++i) {
        const auto& r = tracks[i];
        const auto i1 = find_index(r, 1);
        if (!i1) {
            return fail(ErrorCode::invalid_argument, "Track " + std::to_string(r.track->number) + " has no INDEX 01.");
        }
        TrackMarker t;
        t.id = s.next_id++;
        t.position = map_position(pieces[i1->first], i1->second);
        t.pause = 0;
        if (i > 0) {
            if (const auto i0 = find_index(r, 0)) {
                t.pause = t.position - map_position(pieces[i0->first], i0->second);
            } else {
                t.pause = static_cast<s64>(r.track->pregap.value_or(0));
            }
        }
        t.data.title = r.track->title;
        t.data.performer = r.track->performer;
        t.data.songwriter = r.track->songwriter;
        t.data.composer = rem_value(r.track->rems, "COMPOSER");
        t.data.isrc = r.track->isrc;
        t.data.pre_emphasis = std::find(r.track->flags.begin(), r.track->flags.end(), "PRE") != r.track->flags.end();
        t.data.copy_permitted = std::find(r.track->flags.begin(), r.track->flags.end(), "DCP") != r.track->flags.end();
        s.tracks.push_back(std::move(t));
        for (const auto& x : r.track->indexes) {
            if (x.number >= 2) {
                const usize f = x.file.value_or(r.file);
                s.indexes.push_back(IndexMarker{s.next_id++, map_position(pieces[f], static_cast<s64>(x.frames))});
            }
        }
    }
    s.disc.title = sheet.title;
    s.disc.performer = sheet.performer;
    s.disc.songwriter = sheet.songwriter;
    s.disc.composer = rem_value(sheet.rems, "COMPOSER");
    s.disc.upc = sheet.catalog;
    auto t = Timeline::from_state(std::move(s));
    if (!t.ok()) {
        return t.error();
    }
    return t.value().state();
}

}  // namespace dc::mastering

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/dvd/project_file.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace dc::dvd {
namespace {

using json = nlohmann::json;

/// An empty JSON array, for fields that are missing.
const json& empty_array() {
    static const json empty = json::array();
    return empty;
}

/// Gives a field of an object without a copy, or an empty array when it is missing.
const json& field(const json& j, const char* key) {
    const auto it = j.find(key);
    return it == j.end() ? empty_array() : *it;
}

/// The names of the link kinds in the file, in the order of LinkKind.
constexpr std::array<std::string_view, 12> kLinkNames{"none",         "menu",   "title",         "chapter",
                                                      "playlist",     "parent", "previous_page", "next_page",
                                                      "calling_menu", "loop",   "stop",          "script"};

/// Gives the name of a link kind.
std::string link_name(LinkKind kind) {
    return std::string(kLinkNames[static_cast<usize>(kind)]);
}

/// Gives the link kind of a name, or none for an unknown name.
LinkKind link_kind(const std::string& name) {
    const auto it = std::find(kLinkNames.begin(), kLinkNames.end(), name);
    return it == kLinkNames.end() ? LinkKind::none : static_cast<LinkKind>(it - kLinkNames.begin());
}

/// Writes a link.
json link_json(const Link& l) {
    json j{{"kind", link_name(l.kind)}};
    if (l.target != 0) {
        j["target"] = l.target;
    }
    if (l.page != 0) {
        j["page"] = l.page;
    }
    if (l.chapter != 0) {
        j["chapter"] = l.chapter;
    }
    return j;
}

/// Reads a link.
Link link_of(const json& j) {
    Link l;
    if (!j.is_object()) {
        return l;
    }
    l.kind = link_kind(j.value("kind", std::string("none")));
    l.target = j.value("target", u64{0});
    l.page = j.value("page", u32{0});
    l.chapter = j.value("chapter", u64{0});
    return l;
}

/// Writes a colour as [r, g, b, a].
json color_json(const Rgba& c) {
    return json::array({c.r, c.g, c.b, c.a});
}

/// Reads a colour, or gives the default for a bad value.
Rgba color_of(const json& j, Rgba fallback) {
    if (!j.is_array() || j.size() != 4) {
        return fallback;
    }
    return {j[0].get<u8>(), j[1].get<u8>(), j[2].get<u8>(), j[3].get<u8>()};
}

/// Writes a rectangle as [left, top, right, bottom].
json rect_json(const Rect& r) {
    return json::array({r.left, r.top, r.right, r.bottom});
}

/// Reads a rectangle, or gives the whole frame for a bad value.
Rect rect_of(const json& j) {
    if (!j.is_array() || j.size() != 4) {
        return {};
    }
    return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>(), j[3].get<double>()};
}

/// Writes a text style.
json style_json(const TextStyle& s) {
    return json{{"font", s.font},     {"color", color_json(s.color)}, {"bold", s.bold},
                {"italic", s.italic}, {"shadow", s.shadow},           {"shadow_color", color_json(s.shadow_color)},
                {"size", s.size}};
}

/// Reads a text style.
TextStyle style_of(const json& j) {
    TextStyle s;
    if (!j.is_object()) {
        return s;
    }
    s.font = j.value("font", s.font);
    s.color = color_of(field(j, "color"), s.color);
    s.bold = j.value("bold", false);
    s.italic = j.value("italic", false);
    s.shadow = j.value("shadow", false);
    s.shadow_color = color_of(field(j, "shadow_color"), s.shadow_color);
    s.size = j.value("size", 0.0);
    return s;
}

/// Writes a menu item with its kind.
json item_json(const MenuItem& item) {
    json j{{"id", item.id}, {"rect", rect_json(item.rect)}};
    if (const auto* t = std::get_if<TextItem>(&item.content)) {
        j["kind"] = "text";
        j["text"] = t->text;
        j["style"] = style_json(t->style);
        j["title"] = t->title;
    } else if (const auto* p = std::get_if<PictureItem>(&item.content)) {
        j["kind"] = "picture";
        j["path"] = p->path;
        j["opacity"] = p->opacity;
    } else if (const auto* b = item.button()) {
        j["kind"] = "button";
        j["label"] = b->label;
        j["style"] = style_json(b->style);
        j["picture"] = b->picture;
        j["link"] = link_json(b->link);
        j["neighbours"] = b->neighbours;
    }
    return j;
}

/// Reads a menu item.
MenuItem item_of(const json& j) {
    MenuItem item;
    item.id = j.value("id", u64{0});
    item.rect = rect_of(field(j, "rect"));
    const auto kind = j.value("kind", std::string("text"));
    if (kind == "picture") {
        item.content = PictureItem{j.value("path", std::string()), j.value("opacity", 1.0)};
    } else if (kind == "button") {
        ButtonItem b;
        b.label = j.value("label", std::string());
        b.style = style_of(field(j, "style"));
        b.picture = j.value("picture", std::string());
        b.link = link_of(field(j, "link"));
        if (const auto& n = field(j, "neighbours"); n.is_array() && n.size() == 4) {
            b.neighbours = n.get<std::array<u64, 4>>();
        }
        item.content = std::move(b);
    } else {
        item.content = TextItem{j.value("text", std::string()), style_of(field(j, "style")), j.value("title", false)};
    }
    return item;
}

/// Writes an optional colour set index (null for none).
json set_json(const std::optional<usize>& set) {
    return set ? json(*set) : json(nullptr);
}

/// Reads an optional colour set index.
std::optional<usize> set_of(const json& j, const char* key, std::optional<usize> fallback) {
    if (!j.contains(key)) {
        return fallback;
    }
    const auto& v = j[key];
    return v.is_null() ? std::nullopt : std::optional<usize>(v.get<usize>());
}

/// Writes a menu.
json menu_json(const Menu& m) {
    json pages = json::array();
    for (const auto& page : m.pages) {
        json items = json::array();
        for (const auto& item : page.items) {
            items.push_back(item_json(item));
        }
        pages.push_back(json{{"items", std::move(items)}});
    }
    return json{{"id", m.id},
                {"name", m.name},
                {"background", m.background},
                {"music", m.music},
                {"length", m.length},
                {"pages", std::move(pages)},
                {"colors",
                 {{"selected", set_json(m.colors.selected)},
                  {"activated", set_json(m.colors.activated)},
                  {"inactive", set_json(m.colors.inactive)}}},
                {"end_action", link_json(m.end_action)},
                {"timeout", m.timeout},
                {"start_script", m.start_script}};
}

/// Reads a menu.
Menu menu_of(const json& j) {
    Menu m;
    m.id = j.value("id", u64{0});
    m.name = j.value("name", std::string());
    m.background = j.value("background", std::string());
    m.music = j.value("music", std::string());
    m.length = j.value("length", s64{0});
    if (const auto& pages = field(j, "pages"); pages.is_array() && !pages.empty()) {
        m.pages.clear();
        for (const auto& page : pages) {
            MenuPage p;
            for (const auto& item : field(page, "items")) {
                p.items.push_back(item_of(item));
            }
            m.pages.push_back(std::move(p));
        }
    }
    const auto& colors = field(j, "colors");
    m.colors.selected = set_of(colors, "selected", m.colors.selected);
    m.colors.activated = set_of(colors, "activated", m.colors.activated);
    m.colors.inactive = set_of(colors, "inactive", m.colors.inactive);
    if (j.contains("end_action")) {
        m.end_action = link_of(j["end_action"]);
    }
    m.timeout = j.value("timeout", m.timeout);
    m.start_script = j.value("start_script", u64{0});
    return m;
}

/// Writes a title.
json title_json(const Title& t) {
    json clips = json::array();
    for (const auto& c : t.clips) {
        clips.push_back(json{{"kind", c.kind == ClipKind::picture ? "picture" : "video"},
                             {"path", c.path},
                             {"in", c.in},
                             {"out", c.out},
                             {"duration", c.duration}});
    }
    json chapters = json::array();
    for (const auto& c : t.chapters) {
        chapters.push_back(json{{"id", c.id}, {"name", c.name}, {"time", c.time}});
    }
    return json{{"id", t.id},
                {"name", t.name},
                {"clips", std::move(clips)},
                {"chapters", std::move(chapters)},
                {"music", t.music},
                {"slide_time", t.slide_time},
                {"crossfade", t.crossfade},
                {"end_action", link_json(t.end_action)}};
}

/// Reads a title.
Title title_of(const json& j) {
    Title t;
    t.id = j.value("id", u64{0});
    t.name = j.value("name", std::string());
    for (const auto& c : field(j, "clips")) {
        t.clips.push_back({c.value("kind", std::string("video")) == "picture" ? ClipKind::picture : ClipKind::video,
                           c.value("path", std::string()), c.value("in", s64{0}), c.value("out", s64{0}),
                           c.value("duration", s64{0})});
    }
    for (const auto& c : field(j, "chapters")) {
        t.chapters.push_back({c.value("id", u64{0}), c.value("name", std::string()), c.value("time", s64{0})});
    }
    t.music = j.value("music", std::string());
    t.slide_time = j.value("slide_time", t.slide_time);
    t.crossfade = j.value("crossfade", t.crossfade);
    if (j.contains("end_action")) {
        t.end_action = link_of(j["end_action"]);
    }
    return t;
}

/// Writes a playlist.
json playlist_json(const Playlist& pl) {
    return json{{"id", pl.id}, {"name", pl.name}, {"titles", pl.titles}, {"end_action", link_json(pl.end_action)}};
}

/// Reads a playlist.
Playlist playlist_of(const json& j) {
    Playlist pl;
    pl.id = j.value("id", u64{0});
    pl.name = j.value("name", std::string());
    pl.titles = j.value("titles", std::vector<u64>{});
    if (j.contains("end_action")) {
        pl.end_action = link_of(j["end_action"]);
    }
    return pl;
}

/// Writes a script with its commands as lines of the text view.
json script_json(const Script& s) {
    json lines = json::array();
    for (const auto& c : s.commands) {
        lines.push_back(command_to_text(c));
    }
    return json{{"id", s.id}, {"name", s.name}, {"commands", std::move(lines)}};
}

/// Reads a script. A line that the text view cannot read fails the whole file.
Result<Script> script_of(const json& j) {
    Script s;
    s.id = j.value("id", u64{0});
    s.name = j.value("name", std::string());
    std::string text;
    for (const auto& line : field(j, "commands")) {
        text += line.get<std::string>() + "\n";
    }
    auto commands = parse_script(text);
    if (!commands.ok()) {
        return fail(ErrorCode::parse, "The script \"" + s.name + "\" is not valid: " + commands.error().message);
    }
    s.commands = std::move(commands.value());
    return s;
}

/// Gives the largest id of a project.
u64 largest_id(const Project& p) {
    u64 top = 0;
    for (const auto& m : p.menus) {
        top = std::max(top, m.id);
        for (const auto& page : m.pages) {
            for (const auto& item : page.items) {
                top = std::max(top, item.id);
            }
        }
    }
    for (const auto& t : p.titles) {
        top = std::max(top, t.id);
        for (const auto& c : t.chapters) {
            top = std::max(top, c.id);
        }
    }
    for (const auto& pl : p.playlists) {
        top = std::max(top, pl.id);
    }
    for (const auto& s : p.scripts) {
        top = std::max(top, s.id);
    }
    return top;
}

}  // namespace

/// Writes the fields in a fixed order with two-space indents.
std::string project_to_json(const Project& p) {
    json sets = json::array();
    for (const auto& set : p.color_sets) {
        json colors = json::array();
        for (const auto& c : set.colors) {
            colors.push_back(color_json(c));
        }
        sets.push_back(std::move(colors));
    }
    json menus = json::array();
    for (const auto& m : p.menus) {
        menus.push_back(menu_json(m));
    }
    json titles = json::array();
    for (const auto& t : p.titles) {
        titles.push_back(title_json(t));
    }
    json playlists = json::array();
    for (const auto& pl : p.playlists) {
        playlists.push_back(playlist_json(pl));
    }
    json scripts = json::array();
    for (const auto& s : p.scripts) {
        scripts.push_back(script_json(s));
    }
    const json root{{"format", kProjectFormat},
                    {"version", kProjectVersion},
                    {"name", p.name},
                    {"standard", p.standard == VideoStandard::pal ? "pal" : "ntsc"},
                    {"aspect", p.aspect == Aspect::widescreen ? "16:9" : "4:3"},
                    {"disc", p.disc == DiscSize::dvd9 ? "dvd9" : "dvd5"},
                    {"first_play", link_json(p.first_play)},
                    {"color_sets", std::move(sets)},
                    {"menus", std::move(menus)},
                    {"titles", std::move(titles)},
                    {"playlists", std::move(playlists)},
                    {"scripts", std::move(scripts)},
                    {"next_id", p.next_id}};
    return root.dump(2);
}

/// Parses the text, checks the format and the version, then reads each part.
Result<Project> project_from_json(std::string_view text) {
    try {
        const json root = json::parse(text);
        if (!root.is_object() || root.value("format", std::string()) != kProjectFormat) {
            return fail(ErrorCode::parse, "The file is not a DVD project of DeckCast.");
        }
        if (root.value("version", 0) > kProjectVersion) {
            return fail(ErrorCode::unsupported, "The DVD project was made by a newer version.");
        }
        Project p;
        p.name = root.value("name", p.name);
        p.standard = root.value("standard", std::string("ntsc")) == "pal" ? VideoStandard::pal : VideoStandard::ntsc;
        p.aspect = root.value("aspect", std::string("4:3")) == "16:9" ? Aspect::widescreen : Aspect::standard;
        p.disc = root.value("disc", std::string("dvd5")) == "dvd9" ? DiscSize::dvd9 : DiscSize::dvd5;
        if (root.contains("first_play")) {
            p.first_play = link_of(root["first_play"]);
        }
        p.color_sets = default_color_sets();
        if (const auto& sets = field(root, "color_sets"); sets.is_array()) {
            for (usize i = 0; i < std::min(sets.size(), kColorSets); ++i) {
                for (usize c = 0; c < 4 && c < sets[i].size(); ++c) {
                    p.color_sets[i].colors[c] = color_of(sets[i][c], p.color_sets[i].colors[c]);
                }
            }
        }
        for (const auto& m : field(root, "menus")) {
            p.menus.push_back(menu_of(m));
        }
        for (const auto& t : field(root, "titles")) {
            p.titles.push_back(title_of(t));
        }
        for (const auto& pl : field(root, "playlists")) {
            p.playlists.push_back(playlist_of(pl));
        }
        for (const auto& s : field(root, "scripts")) {
            auto script = script_of(s);
            if (!script.ok()) {
                return script.error();
            }
            p.scripts.push_back(std::move(script.value()));
        }
        p.next_id = std::max(root.value("next_id", u64{1}), largest_id(p) + 1);
        return p;
    } catch (const json::exception& e) {
        return fail(ErrorCode::parse, std::string("The DVD project file is not valid: ") + e.what());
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

}  // namespace dc::dvd

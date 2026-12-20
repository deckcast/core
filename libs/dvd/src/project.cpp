// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/project.hpp>

#include <algorithm>
#include <utility>

namespace dc::dvd {
namespace {

/// Finds a part by its id in a list, or gives nullptr.
template <typename List>
auto* find_in(List& list, u64 id) noexcept {
    const auto it = std::find_if(list.begin(), list.end(), [id](const auto& part) {
        /// Compares the id of one part.
        return part.id == id;
    });
    return it == list.end() ? nullptr : &*it;
}

/// Makes a link none when it points to an id.
void clear_link(Link& link, u64 id) noexcept {
    if ((link.target == id && link.kind != LinkKind::none) || (link.kind == LinkKind::chapter && link.chapter == id)) {
        link = Link{};
    }
}

}  // namespace

/// Uses the capacities of the mechanics sheet of the reference design.
u64 disc_sectors(DiscSize size) noexcept {
    return size == DiscSize::dvd9 ? 4169040 : 2293520;
}

/// Both standards are 720 pixels wide.
u32 frame_width(VideoStandard) noexcept {
    return 720;
}

/// NTSC has 480 lines and PAL 576.
u32 frame_height(VideoStandard standard) noexcept {
    return standard == VideoStandard::pal ? 576 : 480;
}

/// NTSC frames are 1001/30000 s and PAL frames 1/25 s.
s64 frame_ticks(VideoStandard standard) noexcept {
    return standard == VideoStandard::pal ? 3600 : 3003;
}

/// Checks the order of the edges and the range 0 to 1.
bool Rect::valid() const noexcept {
    return left >= 0.0 && top >= 0.0 && right <= 1.0 && bottom <= 1.0 && left < right && top < bottom;
}

/// Compares each edge with the edge of the outer rectangle.
bool Rect::inside(const Rect& outer) const noexcept {
    return left >= outer.left && top >= outer.top && right <= outer.right && bottom <= outer.bottom;
}

/// Leaves out half of the fraction on each side.
Rect safe_area(double fraction) noexcept {
    const double half = std::clamp(fraction, 0.0, 1.0) / 2.0;
    return {half, half, 1.0 - half, 1.0 - half};
}

/// Searches the menus.
const Menu* Project::find_menu(u64 id) const noexcept {
    return find_in(menus, id);
}

/// Searches the menus.
Menu* Project::find_menu(u64 id) noexcept {
    return find_in(menus, id);
}

/// Searches the titles.
const Title* Project::find_title(u64 id) const noexcept {
    return find_in(titles, id);
}

/// Searches the titles.
Title* Project::find_title(u64 id) noexcept {
    return find_in(titles, id);
}

/// Searches the playlists.
const Playlist* Project::find_playlist(u64 id) const noexcept {
    return find_in(playlists, id);
}

/// Searches the playlists.
Playlist* Project::find_playlist(u64 id) noexcept {
    return find_in(playlists, id);
}

/// Searches the scripts.
const Script* Project::find_script(u64 id) const noexcept {
    return find_in(scripts, id);
}

/// Searches the scripts.
Script* Project::find_script(u64 id) noexcept {
    return find_in(scripts, id);
}

/// Looks for the target of the kinds that have one.
bool Project::link_valid(const Link& link) const noexcept {
    switch (link.kind) {
        case LinkKind::menu: {
            const auto* menu = find_menu(link.target);
            return menu != nullptr && link.page < menu->pages.size();
        }
        case LinkKind::title: return find_title(link.target) != nullptr;
        case LinkKind::chapter: {
            const auto* title = find_title(link.target);
            return title != nullptr && find_in(title->chapters, link.chapter) != nullptr;
        }
        case LinkKind::playlist: return find_playlist(link.target) != nullptr;
        case LinkKind::script: return find_script(link.target) != nullptr;
        default: return true;
    }
}

/// Yellow and red highlights with a dark edge, and two grey sets.
std::array<ColorSet, kColorSets> default_color_sets() noexcept {
    const Rgba clear{0, 0, 0, 0};
    const Rgba edge{16, 16, 16, 255};
    return {{
        {{clear, Rgba{255, 220, 0, 128}, edge, Rgba{255, 220, 0, 255}}},
        {{clear, Rgba{230, 40, 40, 128}, edge, Rgba{230, 40, 40, 255}}},
        {{clear, Rgba{128, 128, 128, 96}, edge, Rgba{200, 200, 200, 255}}},
        {{clear, Rgba{64, 64, 64, 96}, edge, Rgba{160, 160, 160, 255}}},
    }};
}

/// Makes the main menu with the title box of the default theme (0.10, 0.17 to 0.90, 0.30, Arial bold with a
/// shadow).
Project new_project(std::string name, VideoStandard standard, Aspect aspect) {
    Project p;
    p.name = std::move(name);
    p.standard = standard;
    p.aspect = aspect;
    p.color_sets = default_color_sets();
    Menu main;
    main.id = p.new_id();
    main.name = "Main Menu";
    MenuItem title;
    title.id = p.new_id();
    title.rect = {0.10, 0.17, 0.90, 0.30};
    TextItem text;
    text.text = p.name;
    text.title = true;
    text.style.bold = true;
    text.style.shadow = true;
    title.content = std::move(text);
    main.pages.front().items.push_back(std::move(title));
    p.menus.push_back(std::move(main));
    return p;
}

/// Adds the title with a chapter at 0.
u64 add_video_title(Project& project, std::string name, std::string path) {
    Title t;
    t.id = project.new_id();
    t.name = std::move(name);
    t.clips.push_back({ClipKind::video, std::move(path), 0, 0, 0});
    t.chapters.push_back({project.new_id(), "Chapter 1", 0});
    project.titles.push_back(std::move(t));
    return project.titles.back().id;
}

/// Adds one picture clip and one chapter for each picture, at the slide time.
u64 add_slideshow(Project& project, std::string name, const std::vector<std::string>& pictures) {
    Title t;
    t.id = project.new_id();
    t.name = std::move(name);
    s64 at = 0;
    for (usize i = 0; i < pictures.size(); ++i) {
        t.clips.push_back({ClipKind::picture, pictures[i], 0, 0, 0});
        t.chapters.push_back({project.new_id(), "Slide " + std::to_string(i + 1), at});
        at += t.slide_time;
    }
    project.titles.push_back(std::move(t));
    return project.titles.back().id;
}

/// Inserts the chapter in time order.
u64 add_chapter(Project& project, u64 title, s64 time, std::string name) {
    auto* t = project.find_title(title);
    if (t == nullptr) {
        return 0;
    }
    Chapter c{project.new_id(), std::move(name), time};
    if (c.name.empty()) {
        c.name = "Chapter " + std::to_string(t->chapters.size() + 1);
    }
    const auto at = std::upper_bound(t->chapters.begin(), t->chapters.end(), time, [](s64 value, const Chapter& ch) {
        /// Orders by time.
        return value < ch.time;
    });
    const u64 id = c.id;
    t->chapters.insert(at, std::move(c));
    return id;
}

/// Appends the script.
u64 add_script(Project& project, std::string name) {
    Script s;
    s.id = project.new_id();
    s.name = std::move(name);
    project.scripts.push_back(std::move(s));
    return project.scripts.back().id;
}

/// Erases the part, then clears every link to it.
bool remove_part(Project& project, u64 id) {
    bool found = false;
    /// Erases the parts of a list with the id.
    auto erase = [&found, id](auto& list) {
        const auto before = list.size();
        std::erase_if(list, [id](const auto& part) {
            /// Compares the id of one part.
            return part.id == id;
        });
        found = found || list.size() != before;
    };
    erase(project.menus);
    erase(project.titles);
    erase(project.playlists);
    erase(project.scripts);
    for (auto& t : project.titles) {
        erase(t.chapters);
    }
    if (!found) {
        return false;
    }
    clear_link(project.first_play, id);
    for (auto& m : project.menus) {
        clear_link(m.end_action, id);
        if (m.start_script == id) {
            m.start_script = 0;
        }
        for (auto& page : m.pages) {
            for (auto& item : page.items) {
                if (auto* b = item.button()) {
                    clear_link(b->link, id);
                }
            }
        }
    }
    for (auto& t : project.titles) {
        clear_link(t.end_action, id);
    }
    for (auto& pl : project.playlists) {
        clear_link(pl.end_action, id);
        std::erase(pl.titles, id);
    }
    for (auto& s : project.scripts) {
        for (auto& command : s.commands) {
            if (auto* jump = std::get_if<JumpCommand>(&command)) {
                clear_link(jump->link, id);
            }
        }
    }
    return true;
}

}  // namespace dc::dvd

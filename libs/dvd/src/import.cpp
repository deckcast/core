// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/import.hpp>

#include <deckcast/dvd/ifo.hpp>
#include <deckcast/dvd/vob.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

namespace dc::dvd {
namespace {

/// The sector size of the VOB files.
constexpr u64 kSector = 2048;
/// The domain number of the video manager menus (title set menus use the title set number).
constexpr u16 kManagerDomain = 0;

/// Gives a text in capital letters.
std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        /// Raises one letter.
        return static_cast<char>(std::toupper(c));
    });
    return text;
}

/// Finds the files of a folder by their names in capital letters.
class FolderFiles {
public:
    /// Lists the folder.
    explicit FolderFiles(const std::filesystem::path& folder) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
            if (entry.is_regular_file(ec)) {
                files_.emplace(upper(entry.path().filename().string()), entry.path());
            }
        }
    }
    /// Gives the file with a name (any letter case), or an empty path.
    [[nodiscard]] std::filesystem::path find(const std::string& name) const {
        auto it = files_.find(upper(name));
        return it == files_.end() ? std::filesystem::path{} : it->second;
    }

private:
    std::map<std::string, std::filesystem::path> files_;  ///< The files by their names in capital letters.
};

/// Reads a whole file, or gives an empty list.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Reads an IFO file with a reader, and its BUP copy when the IFO cannot be read.
template <typename T, typename Reader>
Result<T> read_ifo(const FolderFiles& files, const std::string& stem, Reader reader) {
    Result<T> result = fail(ErrorCode::not_found, "The file " + stem + ".IFO is not in the folder");
    for (const char* ext : {".IFO", ".BUP"}) {
        const auto file = files.find(stem + ext);
        if (file.empty()) {
            continue;
        }
        result = reader(read_file(file));
        if (result.ok()) {
            return result;
        }
    }
    return result;
}

/// The VOB files of a VOBS one after the other: the sector where each file starts.
class Vobs {
public:
    /// Keeps the files that exist and their sizes in sectors.
    void add(const std::filesystem::path& file) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (!ec) {
            files_.push_back({file, total_, size / kSector});
            total_ += size / kSector;
        }
    }
    /// Gives the parts of the files for sectors first to last (from the start of the VOBS), split at the file ends.
    [[nodiscard]] std::vector<VobSpan> spans(u64 first, u64 last) const {
        std::vector<VobSpan> out;
        for (const auto& f : files_) {
            const u64 begin = std::max(first, f.start);
            const u64 end = std::min(last + 1, f.start + f.sectors);
            if (begin < end) {
                out.push_back({f.file, begin - f.start, end - begin});
            }
        }
        return out;
    }
    /// Gives the file and the sector in it of a sector of the VOBS, or an empty path.
    [[nodiscard]] std::pair<std::filesystem::path, u64> locate(u64 sector) const {
        for (const auto& f : files_) {
            if (sector >= f.start && sector < f.start + f.sectors) {
                return {f.file, sector - f.start};
            }
        }
        return {};
    }

private:
    /// One file of the VOBS.
    struct File {
        std::filesystem::path file;  ///< The VOB file.
        u64 start{0};                ///< The first sector of the file in the VOBS.
        u64 sectors{0};              ///< The size in sectors.
    };
    std::vector<File> files_;  ///< The files in order.
    u64 total_{0};             ///< The sectors of the files so far.
};

/// Adds the cells of a PGC as parts of the VOBS, and joins a cell to the part before it when they touch.
std::vector<VobSpan> cell_spans(const Vobs& vobs, const IfoPgc& pgc) {
    std::vector<VobSpan> out;
    for (const auto& cell : pgc.cells) {
        for (auto& span : vobs.spans(cell.first_sector, cell.last_sector)) {
            if (!out.empty() && out.back().file == span.file &&
                out.back().first_sector + out.back().sectors == span.first_sector) {
                out.back().sectors += span.sectors;
            } else {
                out.push_back(std::move(span));
            }
        }
    }
    return out;
}

/// Gives the ticks of a number of frames.
s64 frames_to_ticks(s64 frames, bool ntsc) noexcept {
    return frames * (ntsc ? 3003 : 3600);
}

/// Converts a palette entry (0, Y, Cr, Cb in studio range) to RGB (ITU-R BT.601).
Rgba palette_rgb(u32 entry, u8 contrast) noexcept {
    const double y = static_cast<double>((entry >> 16) & 0xff) - 16.0;
    const double cr = static_cast<double>((entry >> 8) & 0xff) - 128.0;
    const double cb = static_cast<double>(entry & 0xff) - 128.0;
    /// Rounds and keeps a value in the range of a byte.
    auto clamp8 = [](double v) { return static_cast<u8>(std::clamp(std::lround(v), 0L, 255L)); };
    return {clamp8(1.164 * y + 1.596 * cr), clamp8(1.164 * y - 0.813 * cr - 0.392 * cb), clamp8(1.164 * y + 2.017 * cb),
            static_cast<u8>(std::min<u32>(255, static_cast<u32>(contrast) * 17))};
}

/// Gives the menu type of a PGC category: the low four bits of the first byte for an entry PGC, else 0.
u8 menu_type(u32 category) noexcept {
    return (category & 0x80000000U) != 0 ? static_cast<u8>((category >> 24) & 0x0f) : 0;
}

/// Names a menu by its domain and its category.
std::string menu_name(u16 domain, u32 category, usize pgcn) {
    const char* kinds[] = {nullptr,         nullptr,      "Title menu", "Root menu",
                           "Subtitle menu", "Audio menu", "Angle menu", "Chapter menu"};
    const u8 type = menu_type(category);
    std::string name = type >= 2 && type <= 7 ? kinds[type] : "Menu " + std::to_string(pgcn);
    if (domain != kManagerDomain) {
        name += " (title set " + std::to_string(domain) + ")";
    }
    return name;
}

/// What the import knows of one menu domain (the video manager or a title set).
struct Domain {
    u16 number{0};                          ///< 0 for the video manager, else the title set.
    std::vector<IfoPgc> pgcs;               ///< The menu PGCs.
    std::map<usize, u64> menus;             ///< The menu id of each PGC with cells, by PGC number.
    std::map<usize, Highlight> highlights;  ///< The highlight of the first cell of a menu, by PGC number.
};

/// The state of an import.
class Importer {
public:
    /// Reads the folder.
    explicit Importer(std::filesystem::path folder) : folder_(std::move(folder)), files_(folder_) {}

    /// Reads the IFO files and makes the project.
    Result<DvdImport> run();

private:
    /// Makes the titles of a title set.
    void add_titles(u16 vts, const TitleSetIfo& set, const Vobs& vobs);
    /// Makes the menus of a domain (without their links).
    void add_menus(Domain& domain, const Vobs& vobs, bool ntsc, u32 height);
    /// Gives the link of a command in a domain and a PGC, or nothing with a note.
    std::optional<Link> decode(const vm::Command& c, u16 domain, usize pgcn, const std::string& where, int depth = 0);
    /// Gives the first link of a list of commands, or a none link.
    Link first_link(const std::vector<vm::Command>& commands, u16 domain, usize pgcn, const std::string& where,
                    int depth = 0);
    /// Gives the menu link to a PGC of a domain: its menu, or the target of a PGC without cells.
    std::optional<Link> menu_link(u16 domain, usize pgcn, int depth);
    /// Gives the entry PGC of a menu type in a domain, or 0.
    usize entry_pgc(u16 domain, u8 type) const;
    /// Gives a domain by its number, or nullptr.
    Domain* find_domain(u16 number);

    std::filesystem::path folder_;                   ///< The VIDEO_TS folder.
    FolderFiles files_;                              ///< Its files.
    DvdImport out_;                                  ///< The result.
    std::vector<Domain> domains_;                    ///< The menu domains.
    std::map<std::pair<u16, u16>, u64> vts_titles_;  ///< The title id by title set and title number.
    std::vector<u64> titles_;                        ///< The title id of each title of the disc.
    std::map<std::pair<u64, u16>, u64> chapters_;    ///< The chapter id by title id and chapter number.
    bool colors_set_{false};                         ///< The colour sets come from a highlight.
};

/// Uses the VIDEO_TS folder in the folder, when there is one.
std::filesystem::path video_ts_folder(const std::filesystem::path& folder) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (entry.is_directory(ec) && upper(entry.path().filename().string()) == "VIDEO_TS") {
            return entry.path();
        }
    }
    return folder;
}

/// Finds a domain.
Domain* Importer::find_domain(u16 number) {
    for (auto& d : domains_) {
        if (d.number == number) {
            return &d;
        }
    }
    return nullptr;
}

/// Looks for the entry bit and the menu type in the categories of the domain.
usize Importer::entry_pgc(u16 domain, u8 type) const {
    for (const auto& d : domains_) {
        if (d.number != domain) {
            continue;
        }
        for (usize i = 0; i < d.pgcs.size(); ++i) {
            if (menu_type(d.pgcs[i].category) == type) {
                return i + 1;
            }
        }
    }
    return 0;
}

/// Gives the menu of the PGC, or follows the commands of a PGC without cells.
std::optional<Link> Importer::menu_link(u16 domain, usize pgcn, int depth) {
    auto* d = find_domain(domain);
    if (d == nullptr || pgcn == 0 || pgcn > d->pgcs.size()) {
        return std::nullopt;
    }
    if (auto it = d->menus.find(pgcn); it != d->menus.end()) {
        return Link{LinkKind::menu, it->second, 0, 0};
    }
    if (depth > 4) {
        return std::nullopt;
    }
    const auto& pgc = d->pgcs[pgcn - 1];
    for (const auto* list : {&pgc.pre, &pgc.post}) {
        for (const auto& c : *list) {
            // A command with a condition may not run: the router of a Dub disc ends with the link to the first page.
            if ((c.bytes[1] & 0x70) != 0) {
                continue;
            }
            const auto notes = out_.notes.size();
            auto link = decode(c, domain, pgcn, {}, depth + 1);
            out_.notes.resize(notes);  // The commands of a router are not the user's commands.
            if (link && link->kind != LinkKind::none && link->kind != LinkKind::loop) {
                return link;
            }
        }
    }
    return std::nullopt;
}

/// Decodes the jump and link commands of the public command tables (Exit, JumpTT, JumpVTS_TT, JumpVTS_PTT, JumpSS,
/// CallSS, LinkPGCN and the LinkSIns codes). Other commands give a note.
std::optional<Link> Importer::decode(const vm::Command& c, u16 domain, usize pgcn, const std::string& where,
                                     int depth) {
    const auto& b = c.bytes;
    const u8 type = static_cast<u8>(b[0] >> 5);
    const u8 cmd = static_cast<u8>(b[1] & 0x0f);
    const bool conditional = (b[1] & 0x70) != 0;
    /// Adds a note about the command and gives nothing.
    auto unknown = [&]() -> std::optional<Link> {
        if (!where.empty()) {
            out_.notes.push_back(where + ": the command \"" + vm::to_string(c) + "\" was not imported");
        }
        return std::nullopt;
    };
    if (b == vm::nop().bytes) {
        return Link{};
    }
    if (conditional || type != 1 || (b[0] & 0x0f) != 0) {
        return unknown();
    }
    /// Gives the title of a title set title, or nothing.
    auto vts_title = [&](u16 vts, u8 ttn) -> std::optional<u64> {
        auto it = vts_titles_.find({vts, ttn});
        return it == vts_titles_.end() ? std::nullopt : std::optional<u64>{it->second};
    };
    if ((b[0] & 0x10) != 0) {  // Jump and call commands.
        switch (cmd) {
            case 1: return Link{LinkKind::stop};
            case 2:
                if (b[5] >= 1 && b[5] <= titles_.size()) {
                    return Link{LinkKind::title, titles_[b[5] - 1u], 0, 0};
                }
                return unknown();
            case 3:
                if (auto t = vts_title(domain, b[5])) {
                    return Link{LinkKind::title, *t, 0, 0};
                }
                return unknown();
            case 5: {
                const auto ptt = static_cast<u16>(((b[2] & 0x03) << 8) | b[3]);
                if (auto t = vts_title(domain, b[5])) {
                    if (auto ch = chapters_.find({*t, ptt}); ch != chapters_.end()) {
                        return Link{LinkKind::chapter, *t, 0, ch->second};
                    }
                }
                return unknown();
            }
            case 6:
            case 8: {
                const u8 selector = static_cast<u8>(b[5] >> 6);
                const u8 menu = static_cast<u8>(b[5] & 0x0f);
                if (selector == 1) {
                    if (auto l = menu_link(kManagerDomain, entry_pgc(kManagerDomain, menu), depth)) {
                        return l;
                    }
                } else if (selector == 2) {
                    const u16 vts = cmd == 6 ? b[4] : domain;
                    if (auto l = menu_link(vts, entry_pgc(vts, menu), depth)) {
                        return l;
                    }
                } else if (selector == 3) {
                    if (auto l = menu_link(kManagerDomain, static_cast<usize>((b[2] << 8) | b[3]) & 0x7fff, depth)) {
                        return l;
                    }
                }
                return unknown();
            }
            default: return unknown();
        }
    }
    switch (cmd) {  // Link commands.
        case 1: {
            const auto sub = static_cast<vm::LinkSub>(b[7] & 0x1f);
            auto* d = find_domain(domain);
            const IfoPgc* pgc = d != nullptr && pgcn >= 1 && pgcn <= d->pgcs.size() ? &d->pgcs[pgcn - 1] : nullptr;
            switch (sub) {
                case vm::LinkSub::top_cell:
                case vm::LinkSub::top_pg:
                case vm::LinkSub::top_pgc: return Link{LinkKind::loop};
                case vm::LinkSub::next_pgc:
                    if (pgc != nullptr) {
                        if (auto l = menu_link(domain, pgc->next, depth)) {
                            return l;
                        }
                    }
                    return unknown();
                case vm::LinkSub::prev_pgc:
                    if (pgc != nullptr) {
                        if (auto l = menu_link(domain, pgc->previous, depth)) {
                            return l;
                        }
                    }
                    return unknown();
                case vm::LinkSub::goup_pgc:
                    if (pgc != nullptr) {
                        if (auto l = menu_link(domain, pgc->go_up, depth)) {
                            return l;
                        }
                    }
                    return unknown();
                default: return unknown();
            }
        }
        case 4:
            if (auto l = menu_link(domain, static_cast<usize>((b[6] << 8) | b[7]) & 0x7fff, depth)) {
                return l;
            }
            return unknown();
        default: return unknown();
    }
}

/// Decodes the commands in order and keeps the first link.
Link Importer::first_link(const std::vector<vm::Command>& commands, u16 domain, usize pgcn, const std::string& where,
                          int depth) {
    for (const auto& c : commands) {
        auto link = decode(c, domain, pgcn, where, depth);
        if (link && link->kind != LinkKind::none) {
            return *link;
        }
    }
    return {};
}

/// Makes a title for each title PGC that the chapter table names, with a chapter at each program of a chapter.
void Importer::add_titles(u16 vts, const TitleSetIfo& set, const Vobs& vobs) {
    for (usize t = 0; t < set.chapters.size(); ++t) {
        const auto& ptts = set.chapters[t];
        if (ptts.empty() || ptts[0][0] == 0 || ptts[0][0] > set.title_pgcs.size()) {
            out_.notes.push_back("Title " + std::to_string(t + 1) + " of title set " + std::to_string(vts) +
                                 " has no program chain");
            continue;
        }
        const u16 pgcn = ptts[0][0];
        const auto& pgc = set.title_pgcs[pgcn - 1u];
        Title title;
        title.id = out_.project.new_id();
        char name[32];
        std::snprintf(name, sizeof name, "TITLE_%02u.mpg", static_cast<unsigned>(out_.titles.size() + 1));
        title.name = "Title " + std::to_string(out_.titles.size() + 1);
        title.clips.push_back({ClipKind::video, name, 0, 0, 0});
        title.end_action = {LinkKind::calling_menu};
        // The start time of each cell.
        std::vector<s64> cell_start(pgc.cells.size() + 1, 0);
        for (usize i = 0; i < pgc.cells.size(); ++i) {
            cell_start[i + 1] = cell_start[i] + frames_to_ticks(pgc.cells[i].frames, set.video.ntsc);
        }
        for (usize p = 0; p < ptts.size(); ++p) {
            if (ptts[p][0] != pgcn) {
                out_.notes.push_back(title.name + ": chapter " + std::to_string(p + 1) +
                                     " is in another program chain and was left out");
                continue;
            }
            const usize program = ptts[p][1];
            if (program == 0 || program > pgc.programs.size() || pgc.programs[program - 1] == 0 ||
                pgc.programs[program - 1] > pgc.cells.size()) {
                continue;
            }
            Chapter chapter;
            chapter.id = out_.project.new_id();
            chapter.time = cell_start[pgc.programs[program - 1] - 1u];
            if (!title.chapters.empty() && chapter.time <= title.chapters.back().time) {
                continue;
            }
            chapters_[{title.id, static_cast<u16>(p + 1)}] = chapter.id;
            title.chapters.push_back(chapter);
        }
        if (title.chapters.empty() || title.chapters.front().time != 0) {
            title.chapters.insert(title.chapters.begin(), Chapter{out_.project.new_id(), {}, 0});
        }
        ImportedStream stream;
        stream.name = name;
        stream.spans = cell_spans(vobs, pgc);
        stream.length = cell_start.back();
        out_.titles[title.id] = std::move(stream);
        vts_titles_[{vts, static_cast<u16>(t + 1)}] = title.id;
        out_.project.titles.push_back(std::move(title));
    }
}

/// Makes a menu with one page for each PGC with cells, and its buttons from the highlight of its first cell.
void Importer::add_menus(Domain& domain, const Vobs& vobs, bool ntsc, u32 height) {
    for (usize i = 0; i < domain.pgcs.size(); ++i) {
        const auto& pgc = domain.pgcs[i];
        if (pgc.cells.empty()) {
            continue;
        }
        Menu menu;
        menu.id = out_.project.new_id();
        menu.name = menu_name(domain.number, pgc.category, i + 1);
        ImportedStream stream;
        char name[48];
        std::snprintf(name, sizeof name, "MENU_%02u_%02u.mpg", static_cast<unsigned>(domain.number),
                      static_cast<unsigned>(i + 1));
        stream.name = name;
        stream.spans = cell_spans(vobs, pgc);
        for (const auto& cell : pgc.cells) {
            stream.length += frames_to_ticks(cell.frames, ntsc);
        }
        stream.still = pgc.cells.back().still == 255 || pgc.still == 255 || stream.length < kTicksPerSecond;
        menu.background = name;
        menu.length = stream.length;
        menu.end_action = {LinkKind::loop};

        const auto [file, sector] = vobs.locate(pgc.cells.front().first_sector);
        if (!file.empty()) {
            const u64 last = sector + (pgc.cells.front().last_sector - pgc.cells.front().first_sector);
            auto highlight = read_cell_highlight(file, static_cast<u32>(sector), static_cast<u32>(last));
            if (highlight.ok() && highlight.value()) {
                const auto& h = *highlight.value();
                std::vector<u64> ids;
                for (const auto& b : h.buttons) {
                    MenuItem item;
                    item.id = out_.project.new_id();
                    ids.push_back(item.id);
                    item.rect = {b.left / 720.0, b.top / static_cast<double>(height), (b.right + 1) / 720.0,
                                 (b.bottom + 1) / static_cast<double>(height)};
                    ButtonItem button;
                    item.content = button;
                    menu.pages[0].items.push_back(item);
                }
                for (usize k = 0; k < h.buttons.size(); ++k) {
                    auto* button = menu.pages[0].items[k].button();
                    for (usize n = 0; n < 4; ++n) {
                        const u8 to = h.buttons[k].neighbours[n];
                        button->neighbours[n] = to >= 1 && to <= ids.size() ? ids[to - 1u] : 0;
                    }
                }
                domain.highlights[i + 1] = h;
                if (!colors_set_ && !h.buttons.empty()) {
                    // The colours of group 1: set 1 when selected, set 2 when activated.
                    const auto& g = h.groups[0];
                    for (usize code = 0; code < 4; ++code) {
                        out_.project.color_sets[0].colors[code] =
                            palette_rgb(pgc.palette[g.selected_color[code] & 0x0f], g.selected_contrast[code]);
                        out_.project.color_sets[1].colors[code] =
                            palette_rgb(pgc.palette[g.action_color[code] & 0x0f], g.action_contrast[code]);
                    }
                    colors_set_ = true;
                }
            }
        }
        domain.menus[i + 1] = menu.id;
        out_.menus[menu.id] = std::move(stream);
        out_.project.menus.push_back(std::move(menu));
    }
}

/// Reads the video manager, each title set, the titles, the menus and then the links.
Result<DvdImport> Importer::run() {
    auto vmg = read_ifo<VideoManagerRead>(files_, "VIDEO_TS", [](const std::vector<u8>& b) {
        /// Reads the video manager.
        return read_video_manager_ifo(b);
    });
    if (!vmg.ok()) {
        return vmg.error();
    }
    auto& project = out_.project;
    project = Project{};
    project.name = folder_.parent_path().filename().string();
    if (project.name.empty()) {
        project.name = "DVD";
    }
    project.color_sets = default_color_sets();

    std::vector<TitleSetIfo> sets;
    for (u16 n = 1; n <= vmg.value().title_sets; ++n) {
        char stem[16];
        std::snprintf(stem, sizeof stem, "VTS_%02u_0", static_cast<unsigned>(n));
        auto set = read_ifo<TitleSetIfo>(files_, stem, [](const std::vector<u8>& b) {
            /// Reads a title set.
            return read_title_set_ifo(b);
        });
        if (!set.ok()) {
            return set.error();
        }
        sets.push_back(std::move(set).value());
    }
    const IfoVideo video = sets.empty() ? vmg.value().vmg.video : sets.front().video;
    project.standard = video.ntsc ? VideoStandard::ntsc : VideoStandard::pal;
    project.aspect = video.widescreen ? Aspect::widescreen : Aspect::standard;
    const u32 height = video.ntsc ? 480 : 576;

    // The titles, in the order of the title table of the disc.
    std::vector<Vobs> title_vobs(sets.size());
    for (u16 n = 1; n <= sets.size(); ++n) {
        for (int k = 1; k <= 9; ++k) {
            char vob[16];
            std::snprintf(vob, sizeof vob, "VTS_%02u_%d.VOB", static_cast<unsigned>(n), k);
            if (const auto file = files_.find(vob); !file.empty()) {
                title_vobs[n - 1u].add(file);
            }
        }
        add_titles(n, sets[n - 1u], title_vobs[n - 1u]);
    }
    for (const auto& t : vmg.value().vmg.titles) {
        auto it = vts_titles_.find({t.title_set, t.title_set_title});
        titles_.push_back(it == vts_titles_.end() ? 0 : it->second);
    }

    // The menus: the video manager first, then each title set.
    domains_.push_back({kManagerDomain, vmg.value().menu_pgcs, {}, {}});
    for (u16 n = 1; n <= sets.size(); ++n) {
        domains_.push_back({n, sets[n - 1u].menu_pgcs, {}, {}});
    }
    for (auto& d : domains_) {
        Vobs vobs;
        char vob[16];
        if (d.number == kManagerDomain) {
            std::snprintf(vob, sizeof vob, "VIDEO_TS.VOB");
        } else {
            std::snprintf(vob, sizeof vob, "VTS_%02u_0.VOB", static_cast<unsigned>(d.number));
        }
        if (const auto file = files_.find(vob); !file.empty()) {
            vobs.add(file);
        }
        add_menus(d, vobs, video.ntsc, height);
    }

    // The links of the buttons, the end actions of the menus and titles, and the first play.
    for (const auto& d : domains_) {
        for (const auto& [pgcn, id] : d.menus) {
            auto* menu = project.find_menu(id);
            const auto& pgc = d.pgcs[pgcn - 1];
            if (!pgc.post.empty()) {
                const Link end = first_link(pgc.post, d.number, pgcn, menu->name + " end");
                if (end.kind != LinkKind::none) {
                    menu->end_action = end.kind == LinkKind::menu && end.target == id ? Link{LinkKind::loop} : end;
                }
            }
        }
    }
    for (const auto& d : domains_) {
        for (const auto& [pgcn, h] : d.highlights) {
            auto* menu = project.find_menu(d.menus.at(pgcn));
            for (usize k = 0; k < h.buttons.size() && k < menu->pages[0].items.size(); ++k) {
                auto* button = menu->pages[0].items[k].button();
                const std::string where = menu->name + ", button " + std::to_string(k + 1);
                if (auto link = decode(h.buttons[k].command, d.number, pgcn, where)) {
                    button->link = *link;
                }
            }
        }
    }
    for (usize n = 0; n < sets.size(); ++n) {
        for (usize t = 0; t < sets[n].chapters.size(); ++t) {
            auto it = vts_titles_.find({static_cast<u16>(n + 1), static_cast<u16>(t + 1)});
            if (it == vts_titles_.end()) {
                continue;
            }
            const auto& pgc = sets[n].title_pgcs[sets[n].chapters[t][0][0] - 1u];
            auto* title = project.find_title(it->second);
            const Link end = first_link(pgc.post, static_cast<u16>(n + 1), 0, title->name + " end");
            if (end.kind != LinkKind::none) {
                title->end_action = end;
            }
        }
    }
    const auto& fp = vmg.value().vmg.first_play;
    std::vector<vm::Command> fp_commands;
    for (const auto* list : {&fp.pre, &fp.post}) {
        for (const auto& c : *list) {
            // The registers start at 0, so a first play that sets a register to 0 changes nothing.
            if (c.bytes[0] == 0x71 && c.bytes[1] == 0 && c.bytes[4] == 0 && c.bytes[5] == 0) {
                continue;
            }
            fp_commands.push_back(c);
        }
    }
    project.first_play = first_link(fp_commands, kManagerDomain, 0, "First play");

    // The menu that the disc shows first becomes the main menu.
    u64 main = 0;
    if (project.first_play.kind == LinkKind::menu) {
        main = project.first_play.target;
    } else if (auto title_menu = menu_link(kManagerDomain, entry_pgc(kManagerDomain, 2), 0)) {
        main = title_menu->target;
    } else if (auto root = menu_link(1, entry_pgc(1, 3), 0)) {
        main = root->target;
    }
    if (main != 0) {
        auto it = std::find_if(project.menus.begin(), project.menus.end(), [main](const Menu& m) {
            /// Finds the main menu.
            return m.id == main;
        });
        std::rotate(project.menus.begin(), it, it + 1);
    }
    if (project.menus.empty()) {
        Menu menu;
        menu.id = project.new_id();
        menu.name = "Main Menu";
        project.menus.push_back(menu);
        out_.notes.push_back("The disc has no menus; the project has an empty main menu");
    }
    return std::move(out_);
}

}  // namespace

/// Finds the VIDEO_TS folder and runs the import.
Result<DvdImport> import_video_ts(const std::filesystem::path& folder) {
    return Importer(video_ts_folder(folder)).run();
}

}  // namespace dc::dvd

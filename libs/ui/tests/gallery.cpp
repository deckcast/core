// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "gallery.hpp"

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::ui::gallery {

namespace {

using std::make_unique;

/// Makes a card with a body.
template <class T>
std::unique_ptr<Card> card(const char* title, const char* caption, std::unique_ptr<T> body) {
    auto c = make_unique<Card>(title, caption);
    c->set_body(std::move(body));
    return c;
}

/// Makes a row with a gap, aligned at the center.
std::unique_ptr<Stack> row(f32 gap) {
    auto r = make_unique<Stack>(Axis::horizontal, gap);
    r->set_align(Align::center);
    return r;
}

/// Makes a column with a gap.
std::unique_ptr<Stack> column(f32 gap, Align align = Align::stretch) {
    auto c = make_unique<Stack>(Axis::vertical, gap);
    c->set_align(align);
    return c;
}

/// Makes a control with a caption below it, as on the knob and meter cards.
std::unique_ptr<Stack> captioned(std::unique_ptr<Widget> control, const char* caption) {
    auto c = column(6, Align::center);
    c->add(std::move(control));
    c->emplace<Label>(caption, TextRole::caption);
    return c;
}

/// Makes the Button card.
std::unique_ptr<Widget> buttons() {
    auto r = row(10);
    r->emplace<Button>("Start ripping", ButtonKind::primary);
    r->emplace<Button>("Cancel");
    r->emplace<ToggleButton>("Lit", true);
    r->emplace<Button>("Disabled").set_enabled(false);
    return card("Button", "All products", std::move(r));
}

/// Makes the Toggle button card.
std::unique_ptr<Widget> toggles() {
    auto r = row(10);
    r->emplace<ToggleButton>("Auto DJ", true);
    r->emplace<ToggleButton>("Key lock");
    r->emplace<ToggleButton>("Quantize", true);
    return card("Toggle button", "Air, Floor, Vox", std::move(r));
}

/// Makes the Icon button card.
std::unique_ptr<Widget> icon_buttons() {
    auto r = row(10);
    r->emplace<IconButton>(Icon::play, true);
    r->emplace<IconButton>(Icon::cue);
    r->emplace<IconButton>(Icon::loop);
    r->emplace<IconButton>(Icon::open_folder);
    r->emplace<IconButton>(Icon::save);
    r->emplace<IconButton>(Icon::edit_tags);
    return card("Icon button", "Floor, Dub, Label", std::move(r));
}

/// Makes the Checkbox and radio card.
std::unique_ptr<Widget> choices() {
    auto r = row(28);
    r->set_align(Align::start);
    auto boxes = column(10, Align::start);
    boxes->emplace<CheckBox>("Normalize", true);
    boxes->emplace<CheckBox>("Write ReplayGain", true);
    boxes->emplace<CheckBox>("Skip silence", false);
    r->add(std::move(boxes));
    r->emplace<RadioGroup>(std::vector<std::string>{"Secure", "Burst", "Paranoid"}, 0);
    return card("Checkbox and radio", "All products", std::move(r));
}

/// Makes the Segmented control and slider card.
std::unique_ptr<Widget> segmented() {
    auto c = column(12);
    c->emplace<SegmentedControl>(std::vector<std::string>{"2 decks", "4 decks", "Stems"}, 0);
    auto values = column(8);
    auto head = make_unique<Stack>(Axis::horizontal);
    head->set_justify(Justify::space_between);
    head->emplace<Label>("Master volume", TextRole::caption);
    head->emplace<Label>(
        "\xE2\x88\x92"
        "3.0 dB",
        TextRole::value);
    values->add(std::move(head));
    values->emplace<Slider>(0.72f);
    c->add(std::move(values));
    return card("Segmented control and slider", "", std::move(c));
}

/// Makes the Knob card.
std::unique_ptr<Widget> knobs() {
    auto r = row(14);
    const char* names[] = {"High", "Mid", "Low"};
    const f32 values[] = {0.5f, 0.68f, 0.3f};
    for (int i = 0; i < 3; ++i) {
        auto k = make_unique<Knob>(values[i], 64.0f);
        k->set_bipolar(true);
        r->add(captioned(std::move(k), names[i]));
    }
    r->add(captioned(make_unique<Knob>(0.75f, 64.0f), "Gain"));
    return card("Knob", "Floor", std::move(r));
}

/// Gives a linear peak for a level in dBFS.
f32 peak(f32 db) {
    return std::pow(10.0f, db / 20.0f);
}

/// Makes a level meter that shows a level.
std::unique_ptr<LevelMeter> meter(f32 db_left, f32 db_right, f32 height = 0) {
    auto m = make_unique<LevelMeter>(2, height);
    m->set_peak(0, peak(db_left));
    m->set_peak(1, peak(db_right));
    return m;
}

/// Makes the Channel fader and meter card.
std::unique_ptr<Widget> faders() {
    auto r = row(8);
    r->add(captioned(make_unique<Fader>(FaderKind::channel, 0.8f, 170.0f), "Ch 1"));
    r->add(meter(-4, -5, 170));
    r->add(captioned(make_unique<Fader>(FaderKind::channel, 0.55f, 170.0f), "Ch 2"));
    r->add(meter(-14, -13, 170));
    auto tempo = make_unique<Fader>(FaderKind::tempo, 0.42f, 170.0f);
    r->add(captioned(std::move(tempo), "Tempo"));
    return card("Channel fader and meter", "Air, Floor", std::move(r));
}

/// Makes the Crossfader card.
std::unique_ptr<Widget> crossfader() {
    auto c = column(8);
    auto ab = make_unique<Stack>(Axis::horizontal);
    ab->set_justify(Justify::space_between);
    ab->emplace<Label>("A", TextRole::caption);
    ab->emplace<Label>("B", TextRole::caption);
    c->add(std::move(ab));
    auto x = make_unique<Fader>(FaderKind::crossfader, 0.38f, 260.0f);
    x->set_flex(0);
    c->add(std::move(x));
    auto curves = row(8);
    curves->emplace<ToggleButton>("Linear");
    curves->emplace<ToggleButton>("Smooth", true);
    curves->emplace<ToggleButton>("Cut");
    c->add(std::move(curves));
    return card("Crossfader", "Air, Floor", std::move(c));
}

/// Makes the Level meter card.
std::unique_ptr<Widget> meters() {
    auto r = row(20);
    r->add(captioned(meter(-1, -2), "Master"));
    r->add(captioned(meter(-14, -16), "Mic"));
    r->add(captioned(meter(-30, -60), "Rec"));
    return card("Level meter", "Air, Floor, Vox", std::move(r));
}

/// Makes the Performance pads card.
std::unique_ptr<Widget> pads() {
    auto g = make_unique<Grid>(4, 8.0f);
    g->emplace<Pad>("1", "0:16.2", Color::hex(0xFF3B5C));
    g->emplace<Pad>("2", "0:48.0", Color::hex(0xFF5A1F));
    g->emplace<Pad>("3", "1:20.4");
    g->emplace<Pad>("4", "2:02.9", Color::hex(0x2EE6A6));
    g->emplace<Pad>("5", "Empty");
    g->emplace<Pad>("6", "3:10.0", Color::hex(0x4D8DFF));
    g->emplace<Pad>("7", "Empty");
    g->emplace<Pad>("8", "Empty").set_enabled(false);
    return card("Performance pads", "Floor", std::move(g));
}

/// Makes one row of the progress list.
std::unique_ptr<Widget> progress_row(const char* track, f32 progress, const char* status, bool done) {
    auto r = row(10);
    auto n = make_unique<Label>(track, TextRole::small);
    n->set_fixed_size({28, 0});
    r->add(std::move(n));
    auto bar = make_unique<ProgressBar>(progress);
    bar->set_done(done);
    bar->set_flex(1);
    r->add(std::move(bar));
    auto s = make_unique<Label>(status, TextRole::value, TextAlign::right);
    s->set_fixed_size({70, 0});
    r->add(std::move(s));
    return r;
}

/// Makes the Progress list card.
std::unique_ptr<Widget> progress() {
    auto c = column(12);
    c->add(progress_row("01", 1.0f, "Accurate", true));
    c->add(progress_row("02", 1.0f, "Accurate", true));
    c->add(progress_row("03", 0.64f, "64%", false));
    c->add(progress_row("04", 0.0f, "Waiting", false));
    return card("Progress list", "Dub, Label, Air", std::move(c));
}

/// Makes the Type card: each text role once.
std::unique_ptr<Widget> type() {
    auto c = column(6, Align::start);
    c->emplace<Label>(
        "\xE2\x88\x92"
        "1:42.8",
        TextRole::display);
    c->emplace<Label>("Rip. Tag. Mix. Sing. Cast.", TextRole::heading);
    c->emplace<Label>("Body text in Archivo, 14 pixels", TextRole::body);
    c->emplace<Label>("Caption: 128.00 BPM \xC2\xB7 03:42 \xC2\xB7 44.1 kHz", TextRole::caption);
    c->emplace<Label>(
        "+8%  +4%  0  \xE2\x88\x92"
        "4%  \xE2\x88\x92"
        "8%",
        TextRole::small);
    return card("Type", "All products", std::move(c));
}

/// Makes the Text field card: a filled field, a field with a selection, an empty field and a disabled field.
std::unique_ptr<Widget> text_fields() {
    auto c = column(10);
    c->emplace<TextField>("Daft Punk - Discovery", "Artist - Album");
    c->emplace<TextField>("One More Time", "Title").select(4, 8);
    c->emplace<TextField>("", "Search the library");
    c->emplace<TextField>("Locked by the rip", "").set_enabled(false);
    return card("Text field", "Label, Dub, Air, Floor", std::move(c));
}

/// Makes the Scroll view card: a track list taller than the view, so that the scroll bar shows.
std::unique_ptr<Widget> scroll() {
    auto list = column(8);
    const char* titles[] = {"One More Time",      "Aerodynamic", "Digital Love", "Harder, Better, Faster, Stronger",
                            "Crescendolls",       "Nightvision", "Superheroes",  "High Life",
                            "Something About Us", "Voyager",     "Veridis Quo",  "Short Circuit"};
    int n = 1;
    for (const char* t : titles) {
        auto r = row(12);
        auto number = make_unique<Label>(std::to_string(n++), TextRole::value, TextAlign::right);
        number->set_fixed_size({22, 0});
        r->add(std::move(number));
        r->emplace<Label>(t, TextRole::body);
        list->add(std::move(r));
    }
    auto view = make_unique<ScrollView>();
    view->set_content(std::move(list));
    view->set_fixed_size({0, 150});
    return card("Scroll view", "All products", std::move(view));
}

/// Makes the Track table card: five tracks, the second one selected, and the keys in green.
std::unique_ptr<Widget> track_table() {
    auto model = std::make_shared<StringTableModel>(std::vector<std::vector<std::string>>{
        {"1", "Midnight Drive", "The Late Shift", "124.00", "8A", "6:12"},
        {"2", "Static Bloom", "Ana Velez", "122.50", "9A", "5:48"},
        {"3", "Harbor Lights", "Kofi Mensah", "126.00", "8B", "7:03"},
        {"4", "Second Wind", "Rue Park", "124.00", "7A", "4:55"},
        {"5", "Low Orbit", "Sela", "120.00", "10A", "6:30"},
    });
    model->set_column_color(4, Color::hex(0x2EE6A6));
    std::vector<Column> cols{
        {"#", 44, 0, TextAlign::right, true},   {"Title", 160, 1}, {"Artist", 160, 1},
        {"BPM", 80, 0, TextAlign::right, true}, {"Key", 60},       {"Length", 80, 0, TextAlign::right, true}};
    auto table = make_unique<Table>(std::move(cols), model);
    table->preselect(1);
    return card("Track table", "All products", std::move(table));
}

/// Makes the Grid table card: the CD tracks of Dub with horizontal and vertical grid lines, the third one
/// selected.
std::unique_ptr<Widget> grid_table() {
    auto model = std::make_shared<StringTableModel>(std::vector<std::vector<std::string>>{
        {"1", "Midnight Drive", "0:00.00", "6:12.40", "1F3A9C20"},
        {"2", "Static Bloom", "6:12.40", "5:48.15", "88D0E471"},
        {"3", "Harbor Lights", "12:00.55", "7:03.02", "03B7AA5E"},
        {"4", "Second Wind", "19:03.57", "4:55.70", "C41D9F08"},
    });
    std::vector<Column> cols{{"#", 44, 0, TextAlign::right, true, false},
                             {"Title", 160, 1, TextAlign::left, false, false},
                             {"Start", 90, 0, TextAlign::right, true, false},
                             {"Length", 90, 0, TextAlign::right, true, false},
                             {"Copy CRC", 100, 0, TextAlign::left, true, false}};
    auto table = make_unique<Table>(std::move(cols), model);
    table->set_grid_lines(GridLines::both);
    table->preselect(2);
    return card("Grid table", "Dub, Label", std::move(table));
}

/// A rip queue: the progress column is green for the tracks that are done.
class RipModel final : public StringTableModel {
public:
    using StringTableModel::StringTableModel;

    /// Gives green for the progress of a track that is done.
    [[nodiscard]] std::optional<Color> cell_color(usize row, usize column) const override {
        if (column == 2 && cell(row, column) == "100%") {
            return Color::hex(0x2EB872);
        }
        return StringTableModel::cell_color(row, column);
    }
};

/// Makes the Rip progress card: a table with a progress bar in a cell of each track, as Dub shows a rip.
std::unique_ptr<Widget> rip_progress() {
    auto model = std::make_shared<RipModel>(std::vector<std::vector<std::string>>{
        {"1", "Midnight Drive", "100%", "Accurate"},
        {"2", "Static Bloom", "100%", "Accurate"},
        {"3", "Harbor Lights", "64%", "Ripping"},
        {"4", "Second Wind", "0%", "Waiting"},
        {"5", "Low Orbit", "", "Skipped"},
    });
    model->set_progress_column(2);
    std::vector<Column> cols{{"#", 44, 0, TextAlign::right, true, false},
                             {"Title", 150, 1, TextAlign::left, false, false},
                             {"Progress", 170, 0, TextAlign::left, true, false},
                             {"Status", 100, 0, TextAlign::left, false, false}};
    auto table = make_unique<Table>(std::move(cols), model);
    table->set_grid_lines(GridLines::horizontal);
    return card("Rip progress", "Dub", std::move(table));
}

/// Makes the Tree card: the library side bar with the crates open and Peak hour selected.
std::unique_ptr<Widget> tree() {
    std::vector<TreeNode> crates{TreeNode("Friday warm-up"), TreeNode("Peak hour"), TreeNode("Closing")};
    std::vector<TreeNode> nodes;
    nodes.emplace_back("Collection", Icon::disc);
    nodes.emplace_back("Crates", Icon::open_folder, std::move(crates));
    nodes.emplace_back("History");
    nodes.emplace_back("Prepare");
    auto t = make_unique<Tree>(std::move(nodes));
    t->preselect(3);
    return card("Tree", "Floor, Label", std::move(t));
}

/// Makes a widget that only takes space, so that the popups of a card fit in the image.
std::unique_ptr<Widget> spacer(f32 height) {
    auto w = make_unique<Widget>();
    w->set_fixed_size({1, height});
    return w;
}

/// Makes a pointer move to a point.
PointerEvent move_to(Point p) {
    PointerEvent e;
    e.position = p;
    return e;
}

/// Finds the first widget of a type in a tree, in tree order, or nullptr.
template <class T>
T* find(Widget& w) {
    if (auto* t = dynamic_cast<T*>(&w)) {
        return t;
    }
    for (const auto& c : w.children()) {
        if (T* t = find<T>(*c)) {
            return t;
        }
    }
    return nullptr;
}

/// Makes the Menus card: a menu bar with the File menu and its Open crate submenu open.
std::unique_ptr<Widget> menus() {
    std::vector<MenuItem> file;
    file.emplace_back("New crate", std::function<void()>{}, "Ctrl+N");
    file.emplace_back("Import tracks\u2026", std::function<void()>{}, "Ctrl+I");
    file.emplace_back("Open crate",
                      std::vector<MenuItem>{MenuItem{"Friday warm-up"}, MenuItem{"Peak hour"}, MenuItem{"Closing"}});
    file.push_back(MenuItem::separator());
    MenuItem waves{"Show waveforms"};
    waves.checked = true;
    file.push_back(std::move(waves));
    MenuItem exp{"Export playlist", std::function<void()>{}, "Ctrl+E"};
    exp.enabled = false;
    file.push_back(std::move(exp));
    file.push_back(MenuItem::separator());
    file.emplace_back("Quit", std::function<void()>{}, "Ctrl+Q");
    std::vector<MenuTitle> titles;
    titles.emplace_back("File", std::move(file));
    titles.emplace_back("Edit", std::vector<MenuItem>{MenuItem{"Undo"}});
    titles.emplace_back("View", std::vector<MenuItem>{MenuItem{"Zoom in"}});
    titles.emplace_back("Help", std::vector<MenuItem>{MenuItem{"About"}});
    auto body = column(0, Align::start);
    body->emplace<MenuBar>(std::move(titles));
    body->add(spacer(250));
    return card("Menus", "All products", std::move(body));
}

/// Opens the File menu of the Menus card, and its submenu with the pointer.
void open_menus(Root& root) {
    auto* bar = find<MenuBar>(*root.content());
    bar->open_menu(root.context(), 0);
    root.dispatch(move_to(bar->menu()->item_rect(2).center()));
}

/// Makes the Drop-down card: the curve list open, and a closed output list.
std::unique_ptr<Widget> dropdowns() {
    auto r = make_unique<Stack>(Axis::horizontal, 16.0f);
    r->set_align(Align::start);
    auto curve = column(6, Align::start);
    curve->emplace<Label>("Crossfade curve", TextRole::caption);
    curve->emplace<Dropdown>(std::vector<std::string>{"Linear", "Smooth", "Sharp cut", "Scratch"}, 1);
    r->add(std::move(curve));
    auto out = column(6, Align::start);
    out->emplace<Label>("Output", TextRole::caption);
    out->emplace<Dropdown>(std::vector<std::string>{"Master 1\u20132", "Booth 3\u20134"});
    r->add(std::move(out));
    auto body = column(0, Align::start);
    body->add(std::move(r));
    body->add(spacer(140));
    return card("Drop-down", "All products", std::move(body));
}

/// Opens the first list of the Drop-down card.
void open_dropdowns(Root& root) {
    find<Dropdown>(*root.content())->open_list(root.context());
}

/// Makes the Tooltip card: a Sync button with its tooltip.
std::unique_ptr<Widget> tooltip() {
    auto r = row(10);
    r->emplace<Button>("Cue");
    auto& sync = r->emplace<Button>("Sync");
    sync.set_tooltip("Match the tempo and the beat grid of the master deck. Hold Shift to match the tempo only.");
    r->emplace<Button>("Master");
    auto body = column(0, Align::start);
    body->add(std::move(r));
    body->add(spacer(64));
    return card("Tooltip", "All products", std::move(body));
}

/// Rests the pointer on the Sync button until its tooltip shows.
void open_tooltip(Root& root) {
    Widget* sync = find<Button>(*root.content())->parent()->children()[1].get();
    root.dispatch(move_to(sync->bounds().center()));
    root.tick(1.0);
    root.tick(2.0);
}

/// Makes the Dialog card: a page below a modal dialog.
std::unique_ptr<Widget> dialog() {
    auto body = column(10, Align::start);
    body->emplace<Label>("Crates");
    body->emplace<Label>("Friday warm-up \u00B7 Peak hour \u00B7 Closing", TextRole::caption);
    body->add(spacer(190));
    return card("Dialog", "All products", std::move(body));
}

/// Shows the Delete crate dialog over the Dialog card.
void open_dialog(Root& root) {
    auto d = make_unique<Dialog>("Delete crate?", 380.0f);
    d->set_body(make_unique<Label>("The tracks stay in your collection.", TextRole::caption));
    d->add_button("Cancel", {}, DialogButton::cancel);
    d->add_button("Delete", {}, DialogButton::accept);
    Dialog::show(root.context(), std::move(d));
}

/// Makes the File dialog card: room for the dc_ui save dialog that open_file_dialog shows.
std::unique_ptr<Widget> file_dialog() {
    auto body = column(10, Align::start);
    body->emplace<Label>("Export crate");
    body->emplace<Label>("The dialog of the system opens when there is one. This is the dc_ui dialog.",
                         TextRole::caption);
    body->add(spacer(560));
    return card("File dialog", "All products", std::move(body));
}

/// Shows the dc_ui save dialog with fixed places and files, so that the picture does not depend on the computer.
void open_file_dialog(Root& root) {
    FileDialogOptions o;
    o.mode = FileDialogMode::save;
    o.title = "Export crate";
    o.file_name = "Friday warm-up.m3u";
    o.filters = {{"Playlists", {"*.m3u", "*.m3u8"}}, {"All files", {}}};
    o.native = false;
    Dialog& d = FileDialog::show(root.context(), o, {});
    auto& browser = static_cast<FileBrowser&>(*d.children().front());
    Context& ctx = root.context();
    browser.set_places(ctx, {{"Home", "/home/dj"},
                             {"Desktop", "/home/dj/Desktop"},
                             {"Music", "/home/dj/Music"},
                             {"Downloads", "/home/dj/Downloads"},
                             {"Computer", "/"}});
    constexpr s64 day = 86400;
    constexpr s64 base = 1796688000;  // 2026-12-08 00:00 UTC.
    std::vector<FolderEntry> entries{
        {"Archive", "/home/dj/Music/Crates/Archive", true, 0, base - 30 * day},
        {"Guest sets", "/home/dj/Music/Crates/Guest sets", true, 0, base - 3 * day + 5400},
        {"Closing.m3u", "/home/dj/Music/Crates/Closing.m3u", false, 1840, base - day + 79200},
        {"Friday warm-up.m3u", "/home/dj/Music/Crates/Friday warm-up.m3u", false, 2310, base + 3600 * 20},
        {"Peak hour 2.m3u", "/home/dj/Music/Crates/Peak hour 2.m3u", false, 1520, base - 7 * day},
        {"Peak hour 10.m3u8", "/home/dj/Music/Crates/Peak hour 10.m3u8", false, 3105, base - 2 * day},
    };
    browser.show_entries(ctx, "/home/dj/Music/Crates", std::move(entries));
    root.layout(root.size());
    browser.table().select(ctx, 3);
}

/// Makes the Images card: covers in image views with the contain and cover fits, and the placeholder.
std::unique_ptr<Widget> images() {
    auto body = row(16);
    body->set_align(Align::start);
    auto square = std::make_shared<const Image>(make_cover(300, 300));
    auto wide = std::make_shared<const Image>(make_cover(400, 220));
    /// Adds a 120-pixel image view with a caption below it.
    const auto add = [&body](std::shared_ptr<const Image> image, ImageFit fit, const char* caption) {
        auto c = column(6, Align::center);
        auto& v = c->emplace<ImageView>(120.0f);
        v.set_fit(fit);
        if (image) {
            v.set_image(std::move(image));
            v.set_accessible_name(caption);
        }
        c->emplace<Label>(caption, TextRole::caption);
        body->add(std::move(c));
    };
    add(square, ImageFit::contain, "Square cover");
    add(wide, ImageFit::contain, "Contain");
    add(wide, ImageFit::cover, "Cover");
    add(nullptr, ImageFit::contain, "No image");
    return card("Images", "Dub \u00B7 Label", std::move(body));
}

/// Makes a row of a label on the left and a value on the right, for the group box and the panel.
std::unique_ptr<Stack> label_value(const char* label, const char* value, TextRole role = TextRole::caption) {
    auto r = row(8);
    auto& l = r->emplace<Label>(label, role);
    l.set_flex(1);
    r->emplace<Label>(value, TextRole::value, TextAlign::right);
    return r;
}

/// Makes the Window card: a menu bar, a toolbar, a splitter with a tag form and a file list, and a status bar.
std::unique_ptr<Widget> window_frame() {
    auto body = column(0);
    std::vector<MenuTitle> titles;
    for (const char* t : {"File", "Edit", "View", "Convert", "Tools", "Help"}) {
        titles.emplace_back(t, std::vector<MenuItem>{MenuItem{"Undo"}});
    }
    body->emplace<MenuBar>(std::move(titles));
    auto& tools = body->emplace<Toolbar>();
    tools.emplace<IconButton>(Icon::open_folder, false, 32.0f);
    tools.emplace<IconButton>(Icon::save, false, 32.0f);
    tools.add_separator();
    tools.emplace<IconButton>(Icon::edit_tags, false, 32.0f);
    auto& search = tools.emplace<TextField>(std::string{}, "Filter files");
    search.set_flex(1);
    auto& split = body->emplace<Splitter>(Axis::horizontal);
    split.set_fixed_size({0, 150});
    split.set_ratio(0.36f);
    auto form = column(6);
    form->set_padding(Insets::all(10));
    form->emplace<Label>("Album", TextRole::caption);
    form->emplace<TextField>("Night Shapes");
    split.set_first(std::move(form));
    auto files = column(10);
    files->set_padding(Insets::all(12));
    for (const char* f :
         {"01 - Sela - Low Orbit.flac", "02 - Sela - Lightwater.flac", "03 - Sela - Night Shapes.flac"}) {
        files->emplace<Label>(f);
    }
    split.set_second(std::move(files));
    body->emplace<StatusBar>("Ready", "12 of 248 files selected \u00B7 1:04:12");
    return card("Window", "Label, Dub, Air", std::move(body));
}

/// Makes the Panel card: the singer rotation of Vox with a menu button.
std::unique_ptr<Widget> panel() {
    auto p = make_unique<Panel>("Singer rotation");
    auto rows = column(12);
    rows->add(label_value("1   Dana K.", "now", TextRole::body));
    rows->add(label_value("2   Marcus", "4 min", TextRole::body));
    rows->add(label_value("3   Priya and Jo", "9 min", TextRole::body));
    p->set_body(std::move(rows));
    p->set_menu({MenuItem{"Add singer"}, MenuItem{"Clear rotation"}});
    return card("Panel", "Vox, Air", std::move(p));
}

/// Makes the Group box card: the master volume of Vox.
std::unique_ptr<Widget> group_box() {
    auto g = make_unique<GroupBox>("Master volume");
    auto rows = column(8);
    rows->add(label_value("Music", "\u22122 dB"));
    rows->emplace<Slider>(0.8f);
    rows->add(label_value("Microphones", "\u22128 dB"));
    rows->emplace<Slider>(0.55f);
    g->set_body(std::move(rows));
    return card("Group box", "Vox, Air", std::move(g));
}

/// Makes the Notice card: a success and an error.
std::unique_ptr<Widget> notices() {
    auto c = column(10);
    c->emplace<Notice>(NoticeKind::success, "Disc ripped",
                       "12 tracks, all accurate. Saved to Music/Sela/Night Shapes.");
    c->emplace<Notice>(NoticeKind::error, "Stream disconnected", "Trying again in 5 s.");
    return card("Notice", "Dub, Air", std::move(c));
}

/// Makes the Notes card: a multi-line field with wrapped text and a wrapped caption.
std::unique_ptr<Widget> notes() {
    auto c = column(8);
    c->emplace<TextArea>(
        "Bring the USB stick with the backup crates.\nSoundcheck at 18:00, doors at 21:00. The "
        "promoter wants the closing set to end on a slow track.",
        "Notes");
    auto& hint = c->emplace<Label>("Notes stay with the event. Ctrl+Enter saves them.", TextRole::caption);
    hint.set_wrap(true);
    return card("Notes", "All products", std::move(c));
}

/// Makes the Lyrics display card: the third word of a line is being sung.
std::unique_ptr<Widget> lyrics() {
    std::vector<LyricLine> lines;
    lines.push_back(LyricLine::from_text("Under the neon light we", 10, 13));
    lines.push_back(LyricLine::from_text("sing until the morning comes", 13.2, 16));
    auto v = make_unique<LyricsView>(std::move(lines));
    v->set_time(11.3);
    return card("Lyrics display", "Vox", std::move(v));
}

/// Makes the Quiz question card: the count-down, a question with a long answer, and the right answer with two choices.
std::unique_ptr<Widget> question() {
    auto c = column(10);
    const auto add = [&c](Question q, const QuestionTime& time) {
        auto& view = c->emplace<QuestionView>(std::move(q));
        view.set_time(time);
    };
    Question q{"Question 3 of 10",
               "Name this song",
               {"Dancing Queen", "Mamma Mia", "Gimme! Gimme! Gimme! (A Man After Midnight)", "Waterloo"},
               std::nullopt,
               {}};
    add(q, {2.4, 15, 15});
    add(q, {0, 9.1, 15});
    add({"Question 4 of 10",
         "Which one of these two bands had a number one song in eleven countries in the same summer?",
         {"The Lumen Coast", "Night Ferry"},
         1,
         {6, 21}},
        {});
    return card("Quiz question", "Vox, Floor", std::move(c));
}

/// Gives the events of the scheduling cards: a week of gigs, radio shows and prep in December 2026.
std::vector<ScheduleEvent> gigs() {
    const Color air = product_color(Product::air, Mode::dark);
    const Color label = product_color(Product::label, Mode::dark);
    const Color dub = product_color(Product::dub, Mode::dark);
    std::vector<ScheduleEvent> e;
    e.emplace_back("Prep crates", Date::of(2026, 12, 7), 18 * 60, 20 * 60);
    e.emplace_back("Radio show", Date::of(2026, 12, 8), 19 * 60, 21 * 60);
    e.back().color = air;
    e.emplace_back("Soundcheck", Date::of(2026, 12, 9), 18 * 60, 19 * 60);
    e.back().color = dub;
    e.emplace_back("Harbor Club", Date::of(2026, 12, 9), 21 * 60, 24 * 60);
    e.emplace_back("Promoter call", Date::of(2026, 12, 9), 18 * 60 + 30, 19 * 60 + 30);
    e.back().color = label;
    e.emplace_back("Release day", Date::of(2026, 12, 11));
    e.back().color = label;
    e.emplace_back("Warm-up set", Date::of(2026, 12, 12), 20 * 60, 22 * 60);
    e.emplace_back("Closing set", Date::of(2026, 12, 12), 22 * 60, 24 * 60);
    e.emplace_back("Mix review", Date::of(2026, 12, 16), 17 * 60, 18 * 60);
    e.back().color = air;
    e.emplace_back("New Year's Eve", Date::of(2026, 12, 31), 22 * 60, 24 * 60);
    return e;
}

/// Makes the Month calendar card: December 2026 with event pills, today on the 8th and the 9th selected.
std::unique_ptr<Widget> calendar() {
    auto cal = make_unique<MonthCalendar>(Date::of(2026, 12, 9));
    cal->set_today(Date::of(2026, 12, 8));
    cal->set_events(gigs());
    return card("Month calendar", "Floor, Air, Label", std::move(cal));
}

/// Makes the Week card: a time grid of a week with block pills, a now line and overlapping events.
std::unique_ptr<Widget> week() {
    auto grid = make_unique<TimeGrid>(Date::of(2026, 12, 7), 7);
    grid->set_hours(17, 24);
    grid->set_now(Date::of(2026, 12, 8), 19 * 60 + 40);
    grid->set_events(gigs());
    return card("Week", "Floor, Air, Label", std::move(grid));
}

/// Makes the Agenda card: the coming events by day.
std::unique_ptr<Widget> agenda() {
    auto list = make_unique<AgendaList>();
    list->set_today(Date::of(2026, 12, 8));
    auto events = gigs();
    events.erase(events.begin());  // The 7th is in the past.
    events.erase(events.begin() + 6, events.end());
    list->set_events(std::move(events));
    return card("Agenda", "Floor, Air, Label", std::move(list));
}

/// Makes the Date picker card: a field with its calendar open.
std::unique_ptr<Widget> date_picker() {
    auto body = column(6, Align::start);
    body->emplace<Label>("Gig date", TextRole::caption);
    auto& picker = body->emplace<DatePicker>(Date::of(2026, 12, 9));
    picker.set_today(Date::of(2026, 12, 8));
    body->add(spacer(300));
    return card("Date picker", "All products", std::move(body));
}

/// Opens the calendar of the Date picker card.
void open_date_picker(Root& root) {
    find<DatePicker>(*root.content())->open_calendar(root.context());
}

/// Makes the Event notes card: a panel with the date, the time and the notes of an event.
std::unique_ptr<Widget> event_notes() {
    auto p = make_unique<Panel>("Harbor Club");
    auto body = column(10);
    auto when = row(10);
    when->emplace<DatePicker>(Date::of(2026, 12, 9));
    when->emplace<Label>("21:00\u201324:00", TextRole::value);
    body->add(std::move(when));
    auto& notes = body->emplace<TextArea>(
        "Closing set, two hours. Bring the backup USB.\nLoad-in through the "
        "side door after 20:00.",
        "Notes");
    notes.set_rows(3);
    p->set_body(std::move(body));
    p->set_menu({MenuItem{"Duplicate"}, MenuItem{"Delete"}});
    return card("Event notes", "Floor, Air", std::move(p));
}

/// Makes the Composed text card: a field while the user types an accent with a dead key.
std::unique_ptr<Widget> composing() {
    auto body = column(6, Align::start);
    body->emplace<Label>("Artist", TextRole::caption);
    body->emplace<TextField>("Beyonc", "Artist").set_fixed_size({260, 0});
    body->emplace<Label>("The accent waits for the next key.", TextRole::caption);
    return card("Composed text", "All products", std::move(body));
}

/// Gives the field of the Composed text card the focus and the accent of a dead key.
void open_composing(Root& root) {
    auto* field = find<TextField>(*root.content());
    root.set_focus(field);
    CompositionEvent e;
    e.text = "\u00B4";
    e.caret = e.text.size();
    root.dispatch(e);
}

/// Gives the beat grid of the demo track: 124 BPM from 0.25 seconds.
BeatGrid demo_grid();

/// Makes a track of 4 minutes at 124 BPM for the deck cards: a pseudo-random level with a kick on each beat, a
/// quiet break from 1:00 to 1:15 and a build after it. The same seed gives the same peaks on all platforms.
std::shared_ptr<const WaveformData> demo_track() {
    auto data = std::make_shared<WaveformData>();
    data->peak_seconds = 0.02;
    const BeatGrid grid = demo_grid();
    u32 seed = 0x2545F491u;
    data->peaks.resize(12000);
    for (usize i = 0; i < data->peaks.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        const f64 t = static_cast<f64>(i) * data->peak_seconds;
        const f64 noise = static_cast<f64>(seed >> 8) / static_cast<f64>(1u << 24);
        const f64 phase = std::fmod(t - grid.first_beat, grid.beat_seconds()) / grid.beat_seconds();
        f64 level = 0.28 + 0.22 * noise;
        if (phase >= 0 && phase < 0.12) {
            level += 0.45 * (1 - phase / 0.12);
        }
        if (t > 60 && t < 75) {
            level *= 0.45;
        }
        data->peaks[i] = static_cast<f32>(std::min(1.0, level));
    }
    return data;
}

/// Gives the beat grid of the demo track: 124 BPM from 0.25 seconds.
BeatGrid demo_grid() {
    return BeatGrid{0.25, 124, 4};
}

/// Gives the hot cues of the demo track.
std::vector<HotCue> demo_cues() {
    return {HotCue{1, 16.2, hot_cue_color(1)}, HotCue{2, 48.0, hot_cue_color(2)}, HotCue{3, 80.4, hot_cue_color(3)},
            HotCue{4, 112.1, hot_cue_color(4)}};
}

/// Makes a column with a widget and a caption below it.
std::unique_ptr<Stack> with_note(std::unique_ptr<Widget> widget, const char* note) {
    auto c = column(10);
    c->add(std::move(widget));
    c->emplace<Label>(note, TextRole::caption);
    return c;
}

/// Makes the Scrolling waveform card: 8 seconds around 1:21.5, with cue 3 just before the play head.
std::unique_ptr<Widget> waveform() {
    auto w = make_unique<ScrollingWaveform>(8.0, 150.0f);
    w->set_waveform(demo_track());
    w->set_beat_grid(demo_grid());
    w->set_cues(demo_cues());
    w->set_position(81.5);
    return card("Scrolling waveform", "Floor",
                with_note(std::move(w), "Beat lines every beat, stronger every bar. Numbered flags are hot cues."));
}

/// Makes the Overview strip card: the whole track, played up to 1:21.5.
std::unique_ptr<Widget> overview() {
    auto w = make_unique<OverviewStrip>(56.0f);
    w->set_waveform(demo_track());
    w->set_cues(demo_cues());
    w->set_position(81.5);
    return card("Overview strip", "Floor, Air", with_note(std::move(w), "Click to jump. The played part is dim."));
}

/// Makes the Position bar card: 1:32 of 3:43 with the next song in the middle.
std::unique_ptr<Widget> position_bar() {
    auto bar = make_unique<PositionBar>(223);
    bar->set_position(92);
    bar->set_caption("Next: Dana K., song 4");
    return card("Position bar", "Vox, Air", std::move(bar));
}

/// Makes the Platter card: the record with the remaining time and the speed.
std::unique_ptr<Widget> platter() {
    auto r = row(24);
    auto& plat = r->emplace<Platter>(140.0f);
    plat.set_duration(243.5);
    plat.set_position(140.7);
    auto info = column(2, Align::start);
    info->emplace<Label>(format_time(140.7 - 243.5, 1), TextRole::display);
    info->emplace<Label>("Remaining", TextRole::caption);
    info->emplace<Label>("33.3 rpm", TextRole::caption);
    r->add(std::move(info));
    return card("Platter", "Floor", std::move(r));
}

/// Makes the Crossfade curve card: the smooth curve with the Air names.
std::unique_ptr<Widget> crossfade_curve() {
    auto curve = make_unique<CrossfadeCurve>(CrossfadeShape::smooth);
    curve->set_labels("Song on air", "Next song");
    return card("Crossfade curve", "Air, Floor", std::move(curve));
}

/// Makes the Transport card: Cue, Play, Sync and Master, and the tempo readout.
std::unique_ptr<Widget> transport() {
    auto r = row(16);
    r->emplace<TransportButton>(TransportKind::cue);
    r->emplace<TransportButton>(TransportKind::play);
    auto sync = column(8);
    sync->emplace<ToggleButton>("Sync", true);
    sync->emplace<ToggleButton>("Master");
    r->add(std::move(sync));
    auto bpm = column(0, Align::start);
    bpm->emplace<Label>("124.00", TextRole::display);
    bpm->emplace<Label>("BPM, 8A", TextRole::caption);
    r->add(std::move(bpm));
    return card("Transport", "Floor, Vox, Air", std::move(r));
}

/// Makes the Tempo fader card: the fader with its scale, the range buttons and Key lock.
std::unique_ptr<Widget> tempo() {
    auto r = row(24);
    auto f = make_unique<Fader>(FaderKind::tempo, 0.5f, 300.0f);
    f->set_marks({"+8%", "+4%", "0", "\u22124%", "\u22128%"});
    r->add(captioned(std::move(f), "Tempo"));
    auto buttons = column(8);
    buttons->emplace<ToggleButton>("\u00B18%", true);
    buttons->emplace<ToggleButton>("\u00B116%");
    buttons->emplace<ToggleButton>("Key lock", true);
    r->add(std::move(buttons));
    return card("Tempo fader", "Floor", std::move(r));
}

/// Makes the Desk buttons card: six jingle slots, one playing and one empty.
std::unique_ptr<Widget> desk_buttons() {
    auto g = make_unique<Grid>(3, 8.0f);
    g->emplace<Pad>("Station ID", "0:07 \u00B7 playing").set_accent(true);
    g->emplace<Pad>("Top of hour", "0:12");
    g->emplace<Pad>("Weather bed", "1:30");
    g->emplace<Pad>("Sweeper 3", "0:04");
    g->emplace<Pad>("Promo: Late Show", "0:30");
    g->emplace<Pad>("Empty", "Drop a file").set_empty(true);
    return card("Desk buttons", "Air", std::move(g));
}

}  // namespace

/// Makes a cover-like image.
Image make_cover(int width, int height) {
    Image img;
    img.width = width;
    img.height = height;
    img.pixels.resize(static_cast<usize>(width) * static_cast<usize>(height));
    const f32 cx = static_cast<f32>(width) * 0.5f;
    const f32 cy = static_cast<f32>(height) * 0.45f;
    const f32 ring = static_cast<f32>(std::min(width, height)) * 0.3f;
    const f32 thick = static_cast<f32>(std::min(width, height)) * 0.06f;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(std::max(1, width - 1));
            const f32 v = static_cast<f32>(y) / static_cast<f32>(std::max(1, height - 1));
            Color c{static_cast<u8>(30 + 200 * u), static_cast<u8>(40 + 80 * v), static_cast<u8>(200 - 150 * u * v),
                    255};
            const f32 d = std::hypot(static_cast<f32>(x) + 0.5f - cx, static_cast<f32>(y) + 0.5f - cy);
            if (std::abs(d - ring) < thick) {
                c = {250, 240, 220, 255};
            }
            if (v > 0.82f && v < 0.9f && u > 0.15f && u < 0.85f) {
                c = {20, 20, 24, 255};
            }
            img.pixels[static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)] = c;
        }
    }
    return img;
}

/// Gives all cards, in the order of the boards.
std::vector<Entry> entries() {
    return {
        {"buttons", buttons, 460},
        {"toggles", toggles},
        {"icon_buttons", icon_buttons},
        {"choices", choices},
        {"segmented", segmented},
        {"knobs", knobs},
        {"faders", faders},
        {"crossfader", crossfader},
        {"meters", meters},
        {"pads", pads},
        {"progress", progress},
        {"type", type},
        {"text_fields", text_fields},
        {"scroll", scroll},
        {"table", track_table, 700},
        {"rip_progress", rip_progress, 560},
        {"grid_table", grid_table, 620},
        {"tree", tree},
        {"menus", menus, 560, open_menus},
        {"dropdown", dropdowns, 400, open_dropdowns},
        {"tooltip", tooltip, 340, open_tooltip},
        {"dialog", dialog, 520, open_dialog},
        {"file_dialog", file_dialog, 820, open_file_dialog},
        {"images", images, 600},
        {"window", window_frame, 600},
        {"panel", panel},
        {"group_box", group_box},
        {"notice", notices, 520},
        {"notes", notes, 400},
        {"lyrics", lyrics, 600},
        {"question", question, 480},
        {"calendar", calendar, 760},
        {"week", week, 760},
        {"agenda", agenda, 420},
        {"date_picker", date_picker, 340, open_date_picker},
        {"event_notes", event_notes, 420},
        {"composing", composing, 340, open_composing},
        {"waveform", waveform, 760},
        {"overview", overview, 420},
        {"position_bar", position_bar, 420},
        {"platter", platter, 420},
        {"crossfade_curve", crossfade_curve, 340},
        {"transport", transport, 520},
        {"tempo", tempo, 340},
        {"desk_buttons", desk_buttons, 560},
    };
}

/// Gives a short name for a theme, for example "floor-dark".
std::string theme_name(const Theme& theme) {
    std::string name = to_string(theme.product);
    for (char& ch : name) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return name + (theme.mode == Mode::dark ? "-dark" : "-light");
}

/// Puts a card on a page, does the layout, runs one tick and renders it.
Image render(const Entry& entry, const Theme& theme, f32 scale) {
    const f32 width = entry.width;
    Root root(theme);
    auto& page = root.set_content(make_unique<Stack>(Axis::vertical));
    page.set_padding(Insets::all(16)).set_align(Align::start);
    auto& c = page.add(entry.make());
    const Size s = c.measure(root.context(), {width, 2000});
    c.set_fixed_size({width, s.height});
    const Size size{width + 32, s.height + 32};
    root.layout(size);
    root.tick(0.0);
    if (entry.open) {
        entry.open(root);
    }
    SoftwareSurface surface(size, scale);
    root.paint(surface.begin());
    surface.end();
    return surface.to_image();
}

}  // namespace dc::ui::gallery

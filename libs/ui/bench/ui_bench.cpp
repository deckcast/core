// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the dc_ui hot paths: text shaping, glyph outlines, layout, input, meters, images and rendering.

#include <benchmark/benchmark.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "../tests/gallery.hpp"
#include "../tests/test_images.hpp"
#include "thorvg_painter.hpp"

namespace dc::ui {
namespace {

/// Shapes a line that is already in the cache: the cost of a cache lookup on each paint.
void BM_ShapeCached(benchmark::State& state) {
    auto font = Font::builtin();
    (void)font->shape("Start ripping", {14});
    for (auto _ : state) {
        benchmark::DoNotOptimize(&font->shape("Start ripping", {14}));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_ShapeCached);

/// Shapes a line with HarfBuzz each time: the cost of new text, such as a changing time readout.
void BM_ShapeUncached(benchmark::State& state) {
    auto font = Font::builtin();
    for (auto _ : state) {
        font->clear_cache();
        benchmark::DoNotOptimize(&font->shape("Write ReplayGain tags to 12 tracks", {14}));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_ShapeUncached);

/// Loads glyph outlines from FreeType with a variable-font instance: the cost of the first paint of new text.
void BM_GlyphOutlines(benchmark::State& state) {
    auto font = Font::builtin();
    const TextRun run = font->shape("ABCDEFGHIJKLMNOPQRSTUVWXYZ", {14, 700});
    for (auto _ : state) {
        font->clear_cache();
        for (const Glyph& g : run.glyphs) {
            benchmark::DoNotOptimize(&font->outline(g.id, run.style));
        }
    }
    state.SetItemsProcessed(state.iterations() * static_cast<s64>(run.glyphs.size()));
}
BENCHMARK(BM_GlyphOutlines);

/// Makes a root that holds every gallery card in a grid, laid out at 1920 × 1080.
std::unique_ptr<Root> gallery_root() {
    auto root = std::make_unique<Root>(Theme::make(Product::floor, Mode::dark));
    auto& grid = root->set_content(std::make_unique<Grid>(4, 16.0f));
    for (const auto& e : gallery::entries()) {
        grid.add(e.make());
    }
    root->layout({1920, 1080});
    return root;
}

/// Measures and arranges the whole gallery: the cost of a layout after a window resize.
void BM_LayoutGallery(benchmark::State& state) {
    auto root = gallery_root();
    for (auto _ : state) {
        root->layout({1920, 1080});
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_LayoutGallery);

/// Sends pointer moves across the gallery: the cost of hit testing and hover changes.
void BM_PointerMove(benchmark::State& state) {
    auto root = gallery_root();
    PointerEvent e;
    e.type = PointerType::move;
    f32 x = 0;
    for (auto _ : state) {
        x = x >= 1900 ? 0 : x + 7;
        e.position = {x, 300};
        benchmark::DoNotOptimize(root->dispatch(e));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PointerMove);

/// Runs one frame tick of 16 stereo meters that get new peaks: the per-frame cost of a 4-deck mixer.
void BM_MeterTick(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& row = root.set_content(std::make_unique<Stack>(Axis::horizontal, 4.0f));
    std::vector<LevelMeter*> meters;
    for (int i = 0; i < 16; ++i) {
        meters.push_back(&row.emplace<LevelMeter>(2));
    }
    root.layout({800, 200});
    f64 t = 0;
    f32 v = 0;
    for (auto _ : state) {
        v = v > 1 ? 0.01f : v + 0.01f;
        for (LevelMeter* m : meters) {
            m->set_peak(0, v);
            m->set_peak(1, v);
        }
        t += 1.0 / 60.0;
        benchmark::DoNotOptimize(root.tick(t));
    }
    state.SetItemsProcessed(state.iterations() * 16);
}
BENCHMARK(BM_MeterTick);

/// Types one character and deletes it again in a field that holds 120 characters, then paints the field: the cost
/// of one key press in a search or tag field. The text is shaped again after each change.
void BM_TextFieldType(benchmark::State& state) {
    Root root(Theme::make(Product::label, Mode::dark));
    auto& field = root.set_content(std::make_unique<TextField>(std::string(120, 'x')));
    root.layout({900, 60});
    root.set_focus(&field, true);
    SoftwareSurface surface({16, 16});
    KeyEvent type;
    type.text = "a";
    KeyEvent erase;
    erase.key = Key::backspace;
    for (auto _ : state) {
        benchmark::DoNotOptimize(root.dispatch(type));
        benchmark::DoNotOptimize(root.dispatch(erase));
        Painter& p = surface.begin();
        root.paint(p);
        surface.end();
    }
    state.SetItemsProcessed(state.iterations() * 2);
}
BENCHMARK(BM_TextFieldType)->Unit(benchmark::kMicrosecond);

/// Runs smooth-scroll frames of a list with N rows in a 600-pixel view, and paints each frame: the per-frame cost
/// of scrolling a track list. The painting must not grow with N, because rows outside the view are not painted.
void BM_ScrollFrame(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& view = root.set_content(std::make_unique<ScrollView>());
    auto& list = view.set_content(std::make_unique<Stack>(Axis::vertical, 4.0f));
    const auto rows = static_cast<int>(state.range(0));
    for (int i = 0; i < rows; ++i) {
        auto& r = list.emplace<Stack>(Axis::horizontal, 12.0f);
        r.emplace<Label>(std::to_string(i + 1), TextRole::value);
        r.emplace<Label>("Harder, Better, Faster, Stronger", TextRole::body);
    }
    root.layout({800, 600});
    SoftwareSurface surface({16, 16});
    PointerEvent wheel;
    wheel.type = PointerType::wheel;
    wheel.position = {400, 300};
    f64 t = 0;
    f32 dir = 1;
    for (auto _ : state) {
        if (view.offset() >= view.max_offset() - 1) {
            dir = -1;
        } else if (view.offset() <= 1) {
            dir = 1;
        }
        wheel.wheel = {0, dir};
        root.dispatch(wheel);
        t += 1.0 / 60.0;
        root.tick(t);
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_ScrollFrame)->Arg(100)->Arg(2000)->Unit(benchmark::kMicrosecond);

/// Draws a new bitmap in the text cache for a 30-character label: the cost of the first frame that shows a text, a
/// color or a subpixel position. Each iteration uses a new color, so each one misses the cache.
void BM_TextCacheMiss(benchmark::State& state) {
    detail::TextCache cache;
    auto font = Font::builtin();
    const TextRun& run = font->shape("Harder, Better, Faster, Stronger", {14});
    u32 n = 0;
    for (auto _ : state) {
        if ((n & 0xFF) == 0) {
            // A new frame from time to time lets the cache remove old bitmaps, as in a window.
            for (int i = 0; i < 3; ++i) {
                cache.begin_frame();
            }
        }
        ++n;
        benchmark::DoNotOptimize(cache.get(run, Color::hex(n & 0xFFFFFF), 1, 0, 0));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_TextCacheMiss)->Unit(benchmark::kMicrosecond);

/// Opens a menu of 30 items over the whole gallery, moves the highlight with the pointer and paints the frame, then
/// closes the menu: the cost of a menu frame while the user moves through it.
void BM_MenuFrame(benchmark::State& state) {
    auto root = gallery_root();
    std::vector<MenuItem> items;
    for (int i = 0; i < 30; ++i) {
        items.emplace_back("Command " + std::to_string(i + 1), std::function<void()>{},
                           "Ctrl+" + std::to_string(i % 10));
    }
    SoftwareSurface surface({16, 16});
    PopupOptions options;
    options.anchor = Rect{400, 40, 80, 24};
    usize n = 0;
    for (auto _ : state) {
        Menu& m = Menu::open(root->context(), items, options);
        PointerEvent move;
        move.position = m.item_rect(n++ % 30).center();
        root->dispatch(move);
        Painter& p = surface.begin();
        root->paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
        root->close_popups();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_MenuFrame)->Unit(benchmark::kMicrosecond);

/// Gives a text of n paragraphs of about 200 characters each, for the wrapping benchmarks.
std::string notes_text(int n) {
    std::string text;
    for (int i = 0; i < n; ++i) {
        text += "Paragraph " + std::to_string(i + 1) +
                ": bring the USB stick with the backup crates, check the booth monitor before the doors open, and "
                "keep the closing set slow so that the room empties without a rush.\n";
    }
    return text;
}

/// Wraps 50 paragraphs at 400 logical pixels: the cost of a layout of a long notes field or a wrapped label.
void BM_WrapText(benchmark::State& state) {
    auto font = Font::builtin();
    const std::string text = notes_text(50);
    for (auto _ : state) {
        benchmark::DoNotOptimize(wrap_text(*font, text, TextStyle{14, 400}, 400).size());
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * static_cast<s64>(text.size()));
}
BENCHMARK(BM_WrapText)->Unit(benchmark::kMicrosecond);

/// Types and deletes one character in a notes field of 50 paragraphs and paints the field: the cost of a key
/// press. The field wraps all text again after each change.
void BM_TextAreaType(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& area = root.set_content(std::make_unique<TextArea>(notes_text(50)));
    area.set_rows(12);
    root.layout({480, 400});
    root.set_focus(&area, true);
    SoftwareSurface surface({16, 16});
    KeyEvent type;
    type.text = "x";
    KeyEvent erase;
    erase.key = Key::backspace;
    usize n = 0;
    for (auto _ : state) {
        root.dispatch((n++ & 1) == 0 ? type : erase);
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_TextAreaType)->Unit(benchmark::kMicrosecond);

/// Gives n events spread over December 2026, at times from 17:00, with some overlaps.
std::vector<ScheduleEvent> busy_month(int n) {
    std::vector<ScheduleEvent> events;
    for (int i = 0; i < n; ++i) {
        const int start = 17 * 60 + (i * 37) % (6 * 60);
        events.emplace_back("Event " + std::to_string(i + 1), Date::of(2026, 12, 1 + i % 31), start, start + 60);
    }
    return events;
}

/// Paints a month calendar with 300 events: the cost of a calendar frame on a busy month.
void BM_CalendarFrame(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& cal = root.set_content(std::make_unique<MonthCalendar>(Date::of(2026, 12, 9)));
    cal.set_events(busy_month(300));
    root.layout({1200, 800});
    SoftwareSurface surface({16, 16});
    for (auto _ : state) {
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_CalendarFrame)->Unit(benchmark::kMicrosecond);

/// Places 300 events of a month in the lanes of a week grid and paints it: the cost of a change to the events.
void BM_TimeGridEvents(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& grid = root.set_content(std::make_unique<TimeGrid>(Date::of(2026, 12, 7), 7));
    grid.set_hours(17, 24);
    root.layout({1200, 800});
    const auto events = busy_month(300);
    SoftwareSurface surface({16, 16});
    for (auto _ : state) {
        grid.set_events(events);
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_TimeGridEvents)->Unit(benchmark::kMicrosecond);

/// Updates the accessibility tree of 200 channel strips (a label, a button, a fader and a check box each) after
/// one fader moves: the cost of the tree changes on each frame.
void BM_AccessUpdate(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    Slider* moving = nullptr;
    for (int i = 0; i < 200; ++i) {
        auto& strip = col.emplace<Stack>(Axis::horizontal);
        strip.emplace<Label>("Channel " + std::to_string(i + 1));
        strip.emplace<Button>("Cue");
        moving = &strip.emplace<Slider>(0.5f);
        strip.emplace<CheckBox>("Sync");
    }
    root.layout({1200, 800});
    AccessTracker tracker;
    (void)tracker.update(root);
    f32 v = 0;
    for (auto _ : state) {
        v = v > 0.9f ? 0.0f : v + 0.01f;
        moving->set_value(v);
        const AccessUpdate u = tracker.update(root);
        benchmark::DoNotOptimize(u.nodes.size());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_AccessUpdate)->Unit(benchmark::kMicrosecond);

/// Makes a model of n library rows: number, title, artist, BPM, key and length.
std::shared_ptr<StringTableModel> library_model(int n) {
    std::vector<std::vector<std::string>> rows;
    rows.reserve(static_cast<usize>(n));
    for (int i = 0; i < n; ++i) {
        rows.push_back({std::to_string(i + 1), "Track title " + std::to_string((i * 7919) % n),
                        "Artist " + std::to_string(i % 977), std::to_string(100 + (i * 13) % 60) + ".00",
                        std::to_string(1 + i % 12) + (i % 2 == 0 ? "A" : "B"),
                        std::to_string(3 + i % 5) + ":" + std::to_string(10 + i % 50)});
    }
    return std::make_shared<StringTableModel>(std::move(rows));
}

/// Moves the cursor one row down in a table of 100 000 rows and paints the frame: the per-frame cost of browsing a
/// whole library with the keyboard. It must not grow with the number of rows.
void BM_TableFrame(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    std::vector<Column> cols{
        {"#", 60, 0, TextAlign::right, true},   {"Title", 200, 1}, {"Artist", 160, 1},
        {"BPM", 80, 0, TextAlign::right, true}, {"Key", 60},       {"Length", 80, 0, TextAlign::right, true}};
    auto& table = root.set_content(std::make_unique<Table>(std::move(cols), library_model(100000)));
    root.layout({1200, 700});
    root.set_focus(&table, true);
    SoftwareSurface surface({16, 16});
    KeyEvent down;
    down.key = Key::down;
    for (auto _ : state) {
        root.dispatch(down);
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_TableFrame)->Unit(benchmark::kMicrosecond);

/// Sorts 100 000 rows by title, as a click on the Title header does.
void BM_TableSort100k(benchmark::State& state) {
    auto model = library_model(100000);
    bool asc = true;
    for (auto _ : state) {
        model->sort(1, asc);
        asc = !asc;
    }
    state.SetItemsProcessed(state.iterations() * 100000);
}
BENCHMARK(BM_TableSort100k)->Unit(benchmark::kMillisecond);

/// Gives a track of 6 minutes with 100 peaks each second, for the waveform benchmarks.
std::shared_ptr<const WaveformData> bench_track() {
    auto data = std::make_shared<WaveformData>();
    data->peak_seconds = 0.01;
    data->peaks.resize(36000);
    u32 seed = 1;
    for (f32& v : data->peaks) {
        seed = seed * 1664525u + 1013904223u;
        v = static_cast<f32>(seed >> 8) / static_cast<f32>(1u << 24);
    }
    return data;
}

/// Paints a scrolling waveform 1600 pixels wide with a beat grid and 8 cues, at a new position each frame: the
/// cost of one deck frame at 60 frames per second.
void BM_WaveformFrame(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& w = root.set_content(std::make_unique<ScrollingWaveform>(8.0, 150.0f));
    w.set_waveform(bench_track());
    w.set_beat_grid(BeatGrid{0.1, 124, 4});
    std::vector<HotCue> cues;
    for (int i = 1; i <= 8; ++i) {
        cues.push_back(HotCue{i, 100.0 + i * 2.0, hot_cue_color(i)});
    }
    w.set_cues(std::move(cues));
    root.layout({1600, 150});
    SoftwareSurface surface({16, 16});
    f64 position = 100;
    for (auto _ : state) {
        position += 1.0 / 60.0;
        w.set_position(position);
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_WaveformFrame)->Unit(benchmark::kMicrosecond);

/// Paints the overview strip of a 6-minute track, 1600 pixels wide: each bar looks at all the peaks of its span.
void BM_OverviewFrame(benchmark::State& state) {
    Root root(Theme::make(Product::floor, Mode::dark));
    auto& w = root.set_content(std::make_unique<OverviewStrip>(56.0f));
    w.set_waveform(bench_track());
    root.layout({1600, 56});
    SoftwareSurface surface({16, 16});
    for (auto _ : state) {
        Painter& p = surface.begin();
        root.paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_OverviewFrame)->Unit(benchmark::kMicrosecond);

/// Gives a folder with 5000 audio files and 200 folders, made once, for the folder list benchmark.
const std::filesystem::path& bench_music_folder() {
    static const std::filesystem::path folder = [] {
        const auto p = std::filesystem::temp_directory_path() / "dc_ui_bench_music";
        std::filesystem::remove_all(p);
        std::filesystem::create_directories(p);
        for (int i = 0; i < 200; ++i) {
            std::filesystem::create_directories(p / ("Crate " + std::to_string(i)));
        }
        for (int i = 0; i < 5000; ++i) {
            std::ofstream(p / ("Track " + std::to_string(i) + (i % 4 == 0 ? ".mp3" : ".flac"))) << "x";
        }
        return p;
    }();
    return folder;
}

/// Reads a folder of 5000 files with the Audio filter, as the dc_ui file dialog does when it opens a folder.
void BM_ListFolder(benchmark::State& state) {
    const auto& folder = bench_music_folder();
    const FileFilter audio{"Audio", {"*.flac", "*.mp3", "*.wav"}};
    for (auto _ : state) {
        auto entries = list_folder(folder, {&audio, false, false});
        benchmark::DoNotOptimize(entries.ok());
    }
    state.SetItemsProcessed(state.iterations() * 5200);
}
BENCHMARK(BM_ListFolder)->Unit(benchmark::kMillisecond);

/// Sorts 20 000 entries: folders first, then names without case and with numbers by value.
void BM_SortEntries(benchmark::State& state) {
    std::vector<FolderEntry> base;
    base.reserve(20000);
    u32 seed = 7;
    for (int i = 0; i < 20000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        FolderEntry e;
        e.name = (seed % 3 == 0 ? "track " : "Track ") + std::to_string(seed % 50000) + ".flac";
        e.folder = seed % 50 == 0;
        base.push_back(std::move(e));
    }
    for (auto _ : state) {
        state.PauseTiming();
        auto entries = base;
        state.ResumeTiming();
        sort_entries(entries);
        benchmark::DoNotOptimize(entries.data());
    }
    state.SetItemsProcessed(state.iterations() * 20000);
}
BENCHMARK(BM_SortEntries)->Unit(benchmark::kMillisecond);

/// Builds the ThorVG scene of the gallery, without rasterizing: the CPU cost of painting on the UI thread.
void BM_PaintGallery(benchmark::State& state) {
    auto root = gallery_root();
    SoftwareSurface surface({16, 16});
    for (auto _ : state) {
        Painter& p = surface.begin();
        root->paint(p);
        benchmark::DoNotOptimize(p.draw_count());
        // Render a tiny surface so that the scene is freed: most shapes fall outside it.
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PaintGallery)->Unit(benchmark::kMicrosecond);

/// Renders the whole gallery with the CPU renderer at 1920 × 1080: the frame cost of the software path.
void BM_RenderGallery1080p(benchmark::State& state) {
    auto root = gallery_root();
    SoftwareSurface surface({1920, 1080});
    for (auto _ : state) {
        root->paint(surface.begin());
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
    state.SetBytesProcessed(state.iterations() * 1920 * 1080 * 4);
}
BENCHMARK(BM_RenderGallery1080p)->Unit(benchmark::kMillisecond);

/// Renders one card at 100% and 200%: the cost of a small repaint, and the effect of the scale.
void BM_RenderCard(benchmark::State& state) {
    const f32 scale = static_cast<f32>(state.range(0));
    const auto entries = gallery::entries();
    const Theme theme = Theme::make(Product::floor, Mode::dark);
    for (auto _ : state) {
        benchmark::DoNotOptimize(gallery::render(entries[5], theme, scale).pixels.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_RenderCard)->Arg(1)->Arg(2)->Unit(benchmark::kMicrosecond);

/// Renders one step of a quiz question on a full screen of a TV: the bar and the seconds move.
void BM_QuestionStep1080p(benchmark::State& state) {
    Root root(Theme::make(Product::vox, Mode::dark));
    auto& view = root.set_content(std::make_unique<QuestionView>(Question{
        "Question 3 of 10", "Name this song", {"Dancing Queen", "Mamma Mia", "Waterloo", "Fernando"}, {}, {}}));
    root.layout({1920, 1080});
    SoftwareSurface surface({1920, 1080});
    s64 step = 0;
    for (auto _ : state) {
        view.set_time({0, 15.0 - static_cast<f64>(step++ % 75) / QuestionView::steps_per_second, 15});
        root.paint(surface.begin());
        surface.end();
        benchmark::DoNotOptimize(surface.pixels().data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_QuestionStep1080p)->Unit(benchmark::kMillisecond);

/// Shows full frames of the whole gallery in a 1920 × 1080 window: painting, rendering and showing the frame.
/// Argument 0 is the CPU renderer, which copies the frame to the window. Argument 1 is the GPU renderer.
/// Skips when there is no window system, or no OpenGL 3.3 for the GPU case.
void BM_WindowFrame(benchmark::State& state) {
    auto created = App::create();
    if (!created.ok()) {
        state.SkipWithMessage(created.error().message);
        return;
    }
    auto app = std::move(created).value();
    WindowOptions options{"dc_ui bench", {1920, 1080}};
    options.renderer = state.range(0) == 0 ? Renderer::cpu : Renderer::gpu;
    auto opened = app->open_window(options, Theme::make(Product::floor, Mode::dark));
    if (!opened.ok()) {
        state.SkipWithMessage(opened.error().message);
        return;
    }
    Window& window = *opened.value();
    auto& grid = window.root().set_content(std::make_unique<Grid>(4, 16.0f));
    for (const auto& e : gallery::entries()) {
        grid.add(e.make());
    }
    (void)app->run_once(0);
    for (auto _ : state) {
        window.root().context().invalidate();
        (void)app->run_once(0);
    }
    state.SetItemsProcessed(state.iterations());
    state.SetLabel(to_string(window.renderer()));
}
BENCHMARK(BM_WindowFrame)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Decodes a 1000 × 1000 JPEG cover, as Dub and Label do for each album on a worker thread.
void BM_DecodeJpeg1000(benchmark::State& state) {
    const std::vector<std::byte> jpeg = test::encode_jpeg(gallery::make_cover(1000, 1000), 90);
    for (auto _ : state) {
        auto img = decode_image(jpeg);
        benchmark::DoNotOptimize(img.value().pixels.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(jpeg.size()));
}
BENCHMARK(BM_DecodeJpeg1000)->Unit(benchmark::kMillisecond);

/// Decodes a 1000 × 1000 PNG cover.
void BM_DecodePng1000(benchmark::State& state) {
    const std::vector<std::byte> png = test::encode_png(gallery::make_cover(1000, 1000));
    for (auto _ : state) {
        auto img = decode_image(png);
        benchmark::DoNotOptimize(img.value().pixels.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(png.size()));
}
BENCHMARK(BM_DecodePng1000)->Unit(benchmark::kMillisecond);

/// Draws a 1000 × 1000 cover in a 160-pixel box at 200% when the cache does not have it: the cost of the first
/// frame after a new cover, or after a resize.
void BM_DrawImageMiss(benchmark::State& state) {
    auto img = std::make_shared<const Image>(gallery::make_cover(1000, 1000));
    detail::ImageCache& cache = detail::ImageCache::for_this_thread();
    SoftwareSurface surface({180, 180}, 2.0f);
    for (auto _ : state) {
        cache.clear();
        Painter& p = surface.begin();
        p.draw_image(img, {10, 10, 160, 160}, {.radius = 6});
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_DrawImageMiss)->Unit(benchmark::kMicrosecond);

/// Draws the same cover on the next frames: the cached pixels go to the screen with no scaling.
void BM_DrawImageCached(benchmark::State& state) {
    auto img = std::make_shared<const Image>(gallery::make_cover(1000, 1000));
    SoftwareSurface surface({180, 180}, 2.0f);
    for (auto _ : state) {
        Painter& p = surface.begin();
        p.draw_image(img, {10, 10, 160, 160}, {.radius = 6});
        surface.end();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_DrawImageCached)->Unit(benchmark::kMicrosecond);

/// Draws a full HD image that is new in each frame, at its own size: the picture of a video.
void BM_DrawVideoFrame(benchmark::State& state) {
    auto img = std::make_shared<Image>(gallery::make_cover(1920, 1080));
    SoftwareSurface surface({1920, 1080});
    for (auto _ : state) {
        img = std::make_shared<Image>(Image{img->width, img->height, std::move(img->pixels)});
        surface.begin().draw_image(img, {0, 0, 1920, 1080});
        surface.end();
        benchmark::DoNotOptimize(surface.pixels().data());
    }
}
BENCHMARK(BM_DrawVideoFrame)->Unit(benchmark::kMillisecond);

}  // namespace
}  // namespace dc::ui

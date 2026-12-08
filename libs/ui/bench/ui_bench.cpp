// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the dc_ui hot paths: text shaping, glyph outlines, layout, input, meters and rendering.

#include <benchmark/benchmark.h>

#include <deckcast/ui/ui.hpp>

#include "../tests/gallery.hpp"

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
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(run.glyphs.size()));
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
    float x = 0;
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
    double t = 0;
    float v = 0;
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
    const float scale = static_cast<float>(state.range(0));
    const auto entries = gallery::entries();
    const Theme theme = Theme::make(Product::floor, Mode::dark);
    for (auto _ : state) {
        benchmark::DoNotOptimize(gallery::render(entries[5], theme, scale).pixels.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_RenderCard)->Arg(1)->Arg(2)->Unit(benchmark::kMicrosecond);

}  // namespace
}  // namespace dc::ui

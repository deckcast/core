// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_ui_gallery: renders the widget gallery of dc_ui to PNG files, one file per card and theme.
// Usage: dc_ui_gallery [OUTPUT_FOLDER] [SCALE]

#include <deckcast/base/types.hpp>

#include <cstdio>
#include <filesystem>
#include <string>

#include "../../libs/ui/tests/gallery.hpp"

using dc::f32;

/// Renders every gallery card in every product theme, in dark and light mode, and writes PNG files.
int main(int argc, char** argv) {
    namespace ui = dc::ui;
    const std::filesystem::path out = argc > 1 ? argv[1] : "ui-gallery";
    const f32 scale = argc > 2 ? std::stof(argv[2]) : 2.0f;
    std::filesystem::create_directories(out);
    int written = 0;
    for (ui::Product p : {ui::Product::deckcast, ui::Product::air, ui::Product::floor, ui::Product::dub,
                          ui::Product::label, ui::Product::vox, ui::Product::roll}) {
        for (ui::Mode m : {ui::Mode::dark, ui::Mode::light}) {
            const ui::Theme theme = ui::Theme::make(p, m);
            for (const auto& entry : ui::gallery::entries()) {
                const auto file = out / (entry.name + "_" + ui::gallery::theme_name(theme) + ".png");
                const auto r = ui::write_png(ui::gallery::render(entry, theme, scale), file);
                if (!r.ok()) {
                    std::fprintf(stderr, "%s\n", r.error().message.c_str());
                    return 1;
                }
                ++written;
            }
        }
    }
    std::printf("Wrote %d images to %s\n", written, out.string().c_str());
    return 0;
}

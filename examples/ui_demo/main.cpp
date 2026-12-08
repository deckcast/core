// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_ui_demo: opens a native window with the widget gallery of dc_ui. The level meters move with a test signal.
// Keys: D changes between dark and light mode. 1 to 6 select the product accent. Esc closes the window.

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/ui/ui.hpp>
#include <deckcast/ui/window.hpp>

#include "../../libs/ui/tests/gallery.hpp"

namespace {

namespace ui = dc::ui;

/// Adds every level meter in a widget tree to a list.
void find_meters(ui::Widget& widget, std::vector<ui::LevelMeter*>& meters) {
    if (auto* m = dynamic_cast<ui::LevelMeter*>(&widget)) {
        meters.push_back(m);
    }
    for (const auto& child : widget.children()) {
        find_meters(*child, meters);
    }
}

/// Gives a test signal level from 0 to 1 for a meter channel at a time: a beat with some variation.
float test_level(double t, int meter, int channel) {
    const double phase = t * 2.1 + meter * 0.7 + channel * 0.35;
    const double beat = std::pow(0.5 + 0.5 * std::sin(phase * 3.14159), 6.0);
    const double wobble = 0.35 + 0.25 * std::sin(t * 0.9 + meter);
    return static_cast<float>(std::min(1.0, beat * 0.9 + wobble * 0.3));
}

}  // namespace

/// Opens the gallery window and runs the event loop.
int main() {
    auto created = ui::App::create();
    if (!created.ok()) {
        std::fprintf(stderr, "dc_ui_demo: %s\n", created.error().message.c_str());
        return 1;
    }
    auto app = std::move(created).value();

    ui::Product product = ui::Product::floor;
    ui::Mode mode = ui::Mode::dark;
    auto opened = app->open_window({"DeckCast widgets", {1460, 900}, {640, 400}}, ui::Theme::make(product, mode));
    if (!opened.ok()) {
        std::fprintf(stderr, "dc_ui_demo: %s\n", opened.error().message.c_str());
        return 1;
    }
    ui::Window& window = *opened.value();
    std::printf("dc_ui_demo: %s window, %s renderer\n", std::string(app->backend()).c_str(),
                ui::to_string(window.renderer()));

    auto& page = window.root().set_content(std::make_unique<ui::Stack>(ui::Axis::vertical, 16.0f));
    page.set_padding(ui::Insets::all(24)).set_align(ui::Align::start);
    page.emplace<ui::Label>("DeckCast widgets", ui::TextRole::display);
    page.emplace<ui::Label>("D: dark or light.  1 to 6: product accent.  Tab: move the focus.  Esc: close.",
                            ui::TextRole::caption);
    auto& grid = page.emplace<ui::Grid>(3, 16.0f);
    for (const auto& entry : ui::gallery::entries()) {
        grid.add(entry.make());
    }

    std::vector<ui::LevelMeter*> meters;
    find_meters(grid, meters);
    window.set_continuous(!meters.empty());
    window.set_on_frame([&](double t) {
        for (std::size_t i = 0; i < meters.size(); ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                meters[i]->set_peak(ch, test_level(t, static_cast<int>(i), ch));
            }
        }
    });

    window.set_on_key([&](const ui::KeyEvent& e) {
        if (e.type != ui::KeyType::down) {
            return;
        }
        if (e.key == ui::Key::escape) {
            window.close();
            return;
        }
        if (e.text == "d" || e.text == "D") {
            mode = mode == ui::Mode::dark ? ui::Mode::light : ui::Mode::dark;
        } else if (e.text.size() == 1 && e.text[0] >= '1' && e.text[0] <= '6') {
            product = static_cast<ui::Product>(e.text[0] - '1');
        } else {
            return;
        }
        window.root().context().set_theme(ui::Theme::make(product, mode));
    });

    return app->run();
}

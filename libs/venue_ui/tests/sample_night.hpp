// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A sample night and a small event loop for the tests and the benchmarks of dc_venue_ui.

#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue_ui/night_page.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace dc::venue_ui::test {

inline constexpr s64 minute = 60'000;

/// 2026-12-25 19:00 UTC, a Friday.
inline constexpr s64 doors = 1'798'225'200'000;

/// Gives a time in minutes after the doors open.
constexpr s64 at(s64 minutes) noexcept {
    return doors + minutes * minute;
}

/// Keeps the posted functions until the test runs them, as the event loop of a window does.
class PostQueue {
public:
    /// Gives a post function for the pages. Any thread can call it.
    [[nodiscard]] app::Post post() {
        return [this](std::function<void()> task) {
            const std::lock_guard lock(mutex_);
            tasks_.push_back(std::move(task));
        };
    }

    /// Runs the posted functions. A function can post more.
    void run() {
        for (;;) {
            std::function<void()> task;
            {
                const std::lock_guard lock(mutex_);
                if (tasks_.empty()) {
                    return;
                }
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            task();
        }
    }

    /// Runs the event loop until the link has no work.
    void settle(NightLink& link) {
        do {
            link.wait_for_worker();
            run();
        } while (link.busy());
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> tasks_;
};

/// Adds a night with four blocks and three moments to a store, and gives its ID.
inline venue::NightId add_sample(venue::NightStore& store) {
    using venue::BlockKind;
    using venue::MomentKind;
    using venue::MomentState;
    const venue::NightId night = store.add_night({0, "Friday at The Anchor", "The Anchor", at(0), at(480)}).value();
    (void)store.add_block({0, night, BlockKind::doors, "", "", "Filler", at(0), at(60)});
    (void)store.add_block({0, night, BlockKind::karaoke, "vox", "Karaoke", "Jo", at(60), at(210)});
    (void)store.add_block({0, night, BlockKind::quiz, "vox", "Quiz", "Jo", at(210), at(230)});
    (void)store.add_block({0, night, BlockKind::dj_set, "floor", "DJ set", "Alex", at(230), at(480)});
    (void)store.add_moment({0, night, MomentKind::sign_up_open, "vox", "", at(60), MomentState::done});
    (void)store.add_moment({0, night, MomentKind::sign_up_close, "vox", "", at(190), MomentState::waiting});
    (void)store.add_moment({0, night, MomentKind::message, "", "Last orders", at(435), MomentState::waiting});
    return night;
}

/// A window with the page of the night.
class PageWindow {
public:
    /// Opens the page of a program on a database, at a time in minutes after the doors open.
    PageWindow(const char* app, const db::Config& config, s64 minutes, ui::Theme theme, bool hours_24 = true)
        : now(at(minutes)),
          root(std::move(theme)),
          column(root.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical))),
          page(root, column.set_padding(ui::Insets::all(16)), queue.post(),
               std::move(venue::NightStore::open(config, app)).value(),
               {.app = app, .clock = VenueClock(TimeZone::utc(), hours_24), .now = [this] { return now; }}) {}

    /// Does what the program does each second, and waits for the answer of the database.
    void tick() {
        page.tick();
        queue.settle(page.link());
        page.tick();
        queue.settle(page.link());
        root.layout({1100, 720});
    }

    /// Waits for the edits, and shows them.
    void settle() {
        queue.settle(page.link());
        root.layout({1100, 720});
    }

    /// Finds the first widget of a type with an accessible name, or gives nullptr.
    template <class W>
    [[nodiscard]] W* find(std::string_view name) {
        W* found = find_in<W>(column, name);
        for (usize i = root.popup_count(); i-- > 0;) {
            if (W* in_popup = find_in<W>(root.popup(i), name)) {
                return in_popup;
            }
        }
        return found;
    }

    /// Clicks a visible button.
    [[nodiscard]] bool click(std::string_view name) {
        auto* button = find<ui::Button>(name);
        if (button == nullptr || !button->visible() || !button->enabled()) {
            return false;
        }
        root.set_focus(button);
        ui::KeyEvent space;
        space.key = ui::Key::space;
        (void)root.dispatch(space);
        settle();
        return true;
    }

    s64 now;
    PostQueue queue;
    ui::Root root;
    ui::Stack& column;
    NightPage page;

private:
    /// Looks in a widget and its children.
    template <class W>
    static W* find_in(ui::Widget& widget, std::string_view name) {
        if (auto* match = dynamic_cast<W*>(&widget); match != nullptr && match->accessible_name() == name) {
            return match;
        }
        for (const auto& child : widget.children()) {
            if (W* found = find_in<W>(*child, name)) {
                return found;
            }
        }
        return nullptr;
    }
};

}  // namespace dc::venue_ui::test

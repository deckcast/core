// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A window without a window system for the tests and the benchmarks of pages: an event loop, a root with one column,
/// and functions that find and click widgets by their names. The screen libraries use it too.

#include <deckcast/app/page.hpp>
#include <deckcast/ui/ui.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

namespace dc::app::test {

/// Keeps the posted functions until the test runs them, as the event loop of a window does.
class PostQueue {
public:
    /// Gives a post function for the pages. Any thread can call it.
    [[nodiscard]] Post post() {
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

    /// Runs the event loop until a link to a store has no work (see db::StoreLink).
    template <class Link>
    void settle(Link& link) {
        do {
            link.wait_for_worker();
            run();
        } while (link.busy());
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> tasks_;
};

/// The base class of a window with pages. A derived class adds the pages.
class TestWindow {
public:
    /// Makes an empty window with a size in logical pixels.
    explicit TestWindow(ui::Theme theme, ui::Size size)
        : root(std::move(theme)),
          column(root.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical)).set_padding(ui::Insets::all(16))),
          size_(size) {}
    TestWindow(const TestWindow&) = delete;
    TestWindow& operator=(const TestWindow&) = delete;
    /// Frees the window.
    virtual ~TestWindow() = default;

    /// Waits for the work of the pages, and shows it.
    virtual void settle() {
        queue.run();
        layout();
    }

    /// Lays out the window.
    void layout() { root.layout(size_); }

    /// Finds the first visible widget of a type with an accessible name, or gives nullptr. It looks in the last dialog
    /// first.
    template <class W>
    [[nodiscard]] W* find(std::string_view name) {
        for (usize i = root.popup_count(); i-- > 0;) {
            if (W* found = find_in<W>(root.popup(i), name)) {
                return found;
            }
        }
        return find_in<W>(column, name);
    }

    /// Clicks a button that is visible and enabled.
    [[nodiscard]] bool click(std::string_view name) {
        auto* button = find<ui::Pressable>(name);
        if (button == nullptr || !button->enabled()) {
            return false;
        }
        root.set_focus(button);
        ui::KeyEvent space;
        space.key = ui::Key::space;
        (void)root.dispatch(space);
        settle();
        return true;
    }

    PostQueue queue;
    ui::Root root;
    ui::Stack& column;

private:
    /// Looks in a widget and its children.
    template <class W>
    static W* find_in(ui::Widget& widget, std::string_view name) {
        if (!widget.visible()) {
            return nullptr;
        }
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

    ui::Size size_;
};

}  // namespace dc::app::test

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A window with the page of the quiz host, for the tests of dc_venue_ui.

#include <deckcast/venue/guest_store.hpp>
#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue_ui/quiz_page.hpp>

#include "sample_night.hpp"
#include "test_window.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::venue_ui::test {

/// Gives a written question whose right answer is the first one.
inline venue::QuizQuestion written(std::string text, std::vector<std::string> choices, s64 answer_ms = 15'000) {
    venue::QuizQuestion q;
    q.text = std::move(text);
    q.choices = std::move(choices);
    q.answer_ms = answer_ms;
    return q;
}

/// A window with the page on a database that has the sample night. A second store does the work of the phones.
class QuizPageWindow : public app::test::TestWindow {
public:
    /// Opens the page of Vox. With songs, the page has the panel for the music.
    QuizPageWindow(const db::Config& config, ui::Theme theme, std::shared_ptr<const venue::QuizSongs> songs = nullptr)
        : TestWindow(std::move(theme), {1200, 860}),
          store(venue::QuizStore::open(config, "floor").value()),
          guests(venue::GuestStore::open(config, "floor").value()),
          night(add_sample(*venue::NightStore::open(config, "vox").value())),
          page(root, column, queue.post(), venue::QuizStore::open(config, "vox").value(), options(std::move(songs))) {
        page.show_night(night);
        this->settle();
    }

    /// Adds a round to the database, and shows it.
    venue::QuizRoundId add_round(const std::vector<venue::QuizQuestion>& questions, const char* title = "Friday mix") {
        const auto id = store->add_round({0, night, 0, title}, questions).value();
        run(1000);
        return id;
    }

    /// Answers the question that is asked now with a phone.
    void answer(const char* name, s64 choice) {
        const auto phone = guests->visit(night, name).value().id;
        (void)guests->set_name(night, phone, name);
        const auto plan = store->plan(night).value();
        (void)store->answer(night, {plan.asked()->id, phone, choice, now});
    }

    /// Moves the clock, with 10 ticks in a second.
    void run(s64 ms) {
        for (const s64 end = now + ms; now < end;) {
            now += 100;
            page.tick();
            queue.settle(page.link());
        }
        layout();
    }

    /// Waits for the edits, and shows them.
    void settle() override {
        queue.settle(page.link());
        layout();
    }

    /// Gives a cell of a table.
    std::string cell(const char* name, usize row, usize column_number) {
        ui::Table* found = find<ui::Table>(name);
        return found != nullptr && row < found->model().row_count()
                   ? std::string(found->model().cell(row, column_number))
                   : "no row";
    }

    /// Selects a row of a table.
    void select(const char* name, usize row) {
        find<ui::Table>(name)->select(root.context(), row);
        layout();
    }

    /// Types a text in a field of the open dialog.
    void type(const char* name, const std::string& text) { find<ui::TextField>(name)->set_text(text); }

    s64 now{at(210)};
    bool phones_on{true};
    std::vector<venue::PhoneId> blocked;
    std::unique_ptr<venue::QuizStore> store;
    std::unique_ptr<venue::GuestStore> guests;
    venue::NightId night;
    QuizPage page;

private:
    /// Gives the options of the page.
    QuizPage::Options options(std::shared_ptr<const venue::QuizSongs> songs) {
        QuizPage::Options out;
        out.now = [this] { return now; };
        out.phones_on = [this] { return phones_on; };
        out.block = [this](venue::NightId, venue::PhoneId phone) { blocked.push_back(phone); };
        if (songs) {
            out.songs = [songs = std::move(songs)] { return songs; };
        }
        return out;
    }
};

}  // namespace dc::venue_ui::test

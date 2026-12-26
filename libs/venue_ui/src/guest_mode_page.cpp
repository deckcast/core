// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/guest_mode_page.hpp>

#include "setting_fields.hpp"

#include <deckcast/base/text.hpp>
#include <deckcast/venue_ui/night_text.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_ui {

namespace {

/// The columns of a list of songs. The rows keep their order, so the columns do not sort.
std::vector<ui::Column> song_columns() {
    return {{"Title", 160, 1, ui::TextAlign::left, false, false},
            {"Artist", 140, 1, ui::TextAlign::left, false, false}};
}

/// Tells if a text has each of the words.
bool has_words(std::string_view text, const std::vector<std::string>& words) {
    return std::ranges::all_of(words, [&](const std::string& w) { return text.find(w) != std::string_view::npos; });
}

/// Gives the words of a text in lower case.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (!text::is_trim_space(c)) {
            word.push_back(text::ascii_lower(c));
        } else if (!word.empty()) {
            words.push_back(std::exchange(word, {}));
        }
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    return words;
}

/// Gives a number of songs, for example "1 song" or "3 songs".
std::string songs_text(s64 count) {
    return std::to_string(count) + (count == 1 ? " song" : " songs");
}

}  // namespace

/// A value outside the range gives the default.
void GuestModeOptions::bind(SettingsMap& map) {
    map.bind("guest_mode.with_plan", with_plan).bind("guest_mode.max_volume", max_volume, {1, 100});
    limits.bind(map, "guest_mode");
    guest.bind(map, "guest_mode");
}

/// Builds the page from the settings.
GuestModePage::GuestModePage(ui::Root& root, ui::Stack& column, app::Post post, GuestModeOptions options,
                             Actions actions)
    : Page(root, std::move(post)), options_(std::move(options)), actions_(std::move(actions)) {
    column.set_gap(12);
    add_notices(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    row.set_flex(1);
    for (const auto build : {&GuestModePage::build_list, &GuestModePage::build_limits}) {
        auto& half = row.emplace<ui::Stack>(ui::Axis::vertical, 12.0F);
        half.set_flex(1);
        (this->*build)(half);
    }
    show({}, false, 0);
}

/// Puts the list below the start button, because the staff looks at it during guest mode only.
void GuestModePage::build_list(ui::Stack& column) {
    auto head = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    status_ = &head->emplace<ui::Label>("");
    status_->set_wrap(true);
    auto& buttons = head->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    start_button_ = &buttons.emplace<ui::Button>("Start guest mode", ui::ButtonKind::primary);
    start_button_->on_click([this] { actions_.start(); });
    pin_button_ = &buttons.emplace<ui::Button>("Set the PIN");
    pin_button_->on_click([this] { actions_.set_pin(); });
    column.emplace<ui::Panel>("Guest mode").set_body(std::move(head));

    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    rows_ = std::make_shared<ui::StringTableModel>();
    table_ = &body->emplace<ui::Table>(song_columns(), rows_, ui::SelectionMode::single);
    table_->set_accessible_name("Songs of the guests");
    table_->set_flex(1);
    table_->on_selection_change([this] { selection_changed(); });
    remove_button_ = &body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).emplace<ui::Button>("Remove the song");
    remove_button_->on_click([this] {
        const auto selected = table_->selected_rows();
        if (!selected.empty() && selected.front() < tracks_.size()) {
            actions_.remove(tracks_[selected.front()]);
        }
    });
    auto& panel = column.emplace<ui::Panel>("Songs of the guests");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Each field saves at once.
void GuestModePage::build_limits(ui::Stack& column) {
    auto form = std::make_unique<app::Form>();
    detail::SettingFields fields(*form, [this] { actions_.save(options_); });
    fields.choice<s64>("Songs for each guest", options_.guest.songs,
                       {{1, "1 song"}, {2, "2 songs"}, {3, "3 songs"}, {5, "5 songs"}, {10, "10 songs"}}, songs_text);
    fields.choice<s64>("In this time", options_.guest.window_ms,
                       {{15 * detail::minute_ms, "15 minutes"},
                        {30 * detail::minute_ms, "30 minutes"},
                        {60 * detail::minute_ms, "1 hour"}},
                       duration_text);
    fields.limits(options_.limits);
    fields.choice<s64>("Highest volume", options_.max_volume, {{50, "50%"}, {70, "70%"}, {85, "85%"}, {100, "100%"}},
                       [](s64 percent) { return std::to_string(percent) + "%"; });
    fields.check("Play songs from the list when nobody selects one", options_.guest.fill);
    fields.check("Start and stop with the jukebox blocks of the night", options_.with_plan);
    form->add_note(
            "The lock cannot stop each shortcut of the system. Use a guest account on a computer that guests "
            "can touch.")
        .set_wrap(true);
    column.emplace<ui::Panel>("Limits").set_body(std::move(form));
}

/// Keeps the selection on the same song when the list changes.
void GuestModePage::show(const std::vector<venue::GuestPick>& waiting, bool has_pin, usize pool_songs) {
    const auto selected = table_->selected_rows();
    const s64 track = !selected.empty() && selected.front() < tracks_.size() ? tracks_[selected.front()] : 0;
    std::vector<std::vector<std::string>> rows;
    tracks_.clear();
    for (const venue::GuestPick& p : waiting) {
        rows.push_back({p.song.title, p.song.artist});
        tracks_.push_back(p.song.track);
    }
    rows_->set_rows(std::move(rows));
    table_->rows_changed(root_.context());
    const auto found = std::ranges::find(tracks_, track);
    table_->select(root_.context(),
                   found == tracks_.end() ? ui::RowList::no_row : static_cast<usize>(found - tracks_.begin()));
    selection_changed();

    status_->set_text(pool_songs == 0 ? "The song list is empty. Select a different list."
                      : !has_pin      ? "Set a PIN first. The staff needs it to leave guest mode."
                                      : "The guests can select from " + songs_text(static_cast<s64>(pool_songs)) + ".");
    start_button_->set_enabled(has_pin && pool_songs != 0);
    pin_button_->set_text(has_pin ? "Change the PIN" : "Set the PIN");
    relayout();
}

/// Uses the selection of the table.
void GuestModePage::selection_changed() {
    remove_button_->set_enabled(!table_->selected_rows().empty());
}

/// Tells the guest what to do next.
const char* answer_text(venue::PickAnswer answer) noexcept {
    using venue::PickAnswer;
    switch (answer) {
        case PickAnswer::accepted: return "Your song is in the list.";
        case PickAnswer::not_in_pool:
        case PickAnswer::not_now: return "This song cannot play now. Select a different one.";
        case PickAnswer::too_many: return "Wait some minutes before you select more songs.";
        case PickAnswer::in_list: return "This song is in the list already.";
        case PickAnswer::too_long: return "This song is too long. Select a different one.";
        case PickAnswer::played_recently: return "This song played a short time ago. Select a different one.";
    }
    return "";
}

/// Makes the texts for the search one time.
GuestScreen::GuestScreen(ui::Root& root, ui::Stack& column, app::Post post, Options options)
    : Page(root, std::move(post)), options_(std::move(options)) {
    for (const venue::PoolSong& song : options_.pool.songs()) {
        entries_.push_back({&song, text::ascii_lower(song.title + "\n" + song.artist)});
    }
    std::ranges::sort(entries_, {}, &Entry::key);

    column.set_gap(12);
    auto& head = column.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F).set_align(ui::Align::center);
    head.emplace<ui::Label>("Pick a song", ui::TextRole::display);
    head.emplace<ui::Spacer>();
    left_ = &head.emplace<ui::Label>("");
    add_notices(column);
    search_ = &column.emplace<ui::TextField>("", "Search for a title or an artist");
    search_->set_accessible_name("Search");
    search_->on_change([this](const std::string& text) { search(text); });
    rows_ = std::make_shared<ui::StringTableModel>();
    table_ = &column.emplace<ui::Table>(song_columns(), rows_, ui::SelectionMode::single);
    table_->set_accessible_name("Songs");
    table_->set_flex(1);
    table_->on_selection_change([this] { refresh(); });
    table_->on_activate([this](usize) { pick(); });
    pick_button_ = &column.emplace<ui::Button>("Add the song to the list", ui::ButtonKind::primary);
    pick_button_->on_click([this] { pick(); });
    now_playing_ = &column.emplace<ui::Label>("", ui::TextRole::heading);
    next_ = &column.emplace<ui::Label>("");
    search({});
}

/// The song and the list change without a touch on this screen.
void GuestScreen::show(const std::optional<venue::PoolSong>& playing) {
    playing_ = playing;
    refresh();
}

/// Stops at the largest number of rows, because a guest types more letters and does not scroll far.
void GuestScreen::search(std::string_view text) {
    const std::vector<std::string> words = words_of(text);
    found_.clear();
    std::vector<std::vector<std::string>> rows;
    for (const Entry& e : entries_) {
        if (found_.size() == max_rows) {
            break;
        }
        if (has_words(e.key, words)) {
            found_.push_back(e.song);
            rows.push_back({e.song->title, e.song->artist});
        }
    }
    rows_->set_rows(std::move(rows));
    table_->rows_changed(root_.context());
    table_->select(root_.context(), ui::RowList::no_row);
    refresh();
}

/// Clears the search after a song is accepted, so that the next guest starts with all the songs.
void GuestScreen::pick() {
    const auto selected = table_->selected_rows();
    if (selected.empty() || selected.front() >= found_.size()) {
        return;
    }
    const venue::PoolSong& song = *found_[selected.front()];
    const auto answer = options_.source.pick(options_.guest, song.track, options_.now());
    const bool accepted = answer == venue::PickAnswer::accepted;
    show_notice(accepted ? ui::NoticeKind::success : ui::NoticeKind::warning, song.title, answer_text(answer));
    if (accepted) {
        search_->set_text({});
        search({});
    }
}

/// The songs show in the order of the list. A song of the same artist can play a little later.
void GuestScreen::refresh() {
    const s64 left = options_.source.picks_left(options_.guest, options_.now());
    left_->set_text(left == 0 ? "Wait some minutes for the next song" : "You can pick " + songs_text(left));
    pick_button_->set_enabled(left > 0 && !table_->selected_rows().empty());
    now_playing_->set_text(playing_ ? "Now: " + detail::song_text(*playing_) : "No song plays");
    const auto& waiting = options_.source.waiting();
    std::string next = "The list is empty. Your song can be next.";
    if (!waiting.empty()) {
        next = "Next: " + detail::song_text(waiting.front().song);
        if (waiting.size() > 1) {
            next += "  (" + std::to_string(waiting.size() - 1) + " more in the list)";
        }
    }
    next_->set_text(std::move(next));
    relayout();
}

}  // namespace dc::venue_ui

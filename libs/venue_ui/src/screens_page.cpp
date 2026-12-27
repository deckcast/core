// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/screens_page.hpp>

#include <deckcast/app/form.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/venue_ui/screen_preview.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace dc::venue_ui {

using client::KaraokeLayout;
using client::ZoneAnchor;
using venue_screens::RoomScreen;
using venue_screens::RoomScreens;
using venue_screens::RoomSettings;
using venue_screens::RoomView;
using venue_screens::ScreenChoice;
using venue_screens::ScreenShow;

namespace {

/// The number of tiles in a row.
constexpr int tile_columns = 4;

/// The time that the names show, in milliseconds.
constexpr s64 names_ms = 10'000;

/// A value and its text in a list.
template <class T>
struct Option {
    T value;
    const char* text;
};

constexpr std::array layouts{Option{KaraokeLayout::lyrics_window, "Lyrics in a small window"},
                             Option{KaraokeLayout::video_window, "Video in a small window"},
                             Option{KaraokeLayout::lyrics_band, "Lyrics at the bottom"},
                             Option{KaraokeLayout::side_by_side, "Side by side"}};
constexpr std::array corners{Option{ZoneAnchor::bottom_right, "Bottom right"},
                             Option{ZoneAnchor::bottom_left, "Bottom left"}, Option{ZoneAnchor::top_right, "Top right"},
                             Option{ZoneAnchor::top_left, "Top left"}};
constexpr std::array window_sizes{Option{0.25, "Small"}, Option{0.35, "Medium"}, Option{0.50, "Large"}};
constexpr std::array message_times{Option<s64>{10'000, "10 seconds"}, Option<s64>{20'000, "20 seconds"},
                                   Option<s64>{60'000, "1 minute"}, Option<s64>{0, "Until you remove it"}};

/// The ready messages. The first one is empty, so that the staff writes a new message.
struct ReadyMessage {
    const char* name;
    const char* title;
    const char* text;
};
constexpr std::array ready_messages{ReadyMessage{"Write a message", "", ""},
                                    ReadyMessage{"Last orders", "Last orders!", "The bar closes soon."},
                                    ReadyMessage{"Lost property", "Did you lose something?", "Ask at the bar."},
                                    ReadyMessage{"Taxi", "Your taxi is outside", ""},
                                    ReadyMessage{"Good night", "Thank you and good night", "Get home safely."}};

/// Gives the texts of a list of options.
template <class T, usize N>
std::vector<std::string> texts_of(const std::array<Option<T>, N>& options) {
    std::vector<std::string> texts;
    for (const Option<T>& o : options) {
        texts.emplace_back(o.text);
    }
    return texts;
}

/// Finds a value in a list of options. An unknown value gives the first one.
template <class T, usize N>
usize index_of(const std::array<Option<T>, N>& options, const T& value) {
    const auto found = std::ranges::find(options, value, &Option<T>::value);
    return found == options.end() ? 0 : static_cast<usize>(found - options.begin());
}

/// Finds the nearest size, because a different program can save each size.
usize nearest_size(f64 width) {
    const auto distance = [width](const Option<f64>& o) { return std::abs(o.value - width); };
    return static_cast<usize>(std::ranges::min_element(window_sizes, {}, distance) - window_sizes.begin());
}

/// Gives the names of the choices.
std::vector<std::string> names_of(const std::vector<ScreenShow>& shows) {
    std::vector<std::string> names;
    for (const ScreenShow show : shows) {
        names.emplace_back(name_of(show));
    }
    return names;
}

/// Adds a field for a file or an address, with a button that opens a file dialog.
ui::TextField& add_video_field(app::Form& form, const std::string& label) {
    auto& row = form.add_field<ui::Stack>(label, ui::Axis::horizontal, 8.0F);
    auto& field = row.emplace<ui::TextField>("", "A file, or udp://239.1.1.1:5000");
    field.set_accessible_name(label);
    field.set_flex(1);
    auto& browse = row.emplace<ui::Button>("Browse");
    browse.set_tooltip("Select the file for: " + label);
    browse.on_click([&field] {
        ui::FileDialogOptions options;
        options.title = "Select a video";
        options.filters = {{"Videos", {"*.mp4", "*.mkv", "*.mov", "*.webm", "*.m4v", "*.ts"}}, {"All files", {"*"}}};
        ui::show_file_dialog(field.root()->context(), std::move(options), [&field](const ui::FileDialogResult& result) {
            if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
                field.set_text(path_to_utf8(result.paths.front()));
            }
        });
    });
    return field;
}

}  // namespace

/// One screen: its picture, its name, its state and what it shows.
class ScreenTile final : public ui::Stack {
public:
    /// Makes the tile. choose gets a new choice, and change opens the dialog.
    ScreenTile(const RoomScreen& screen, std::vector<ScreenShow> shows, std::function<void(const ScreenChoice&)> choose,
               std::function<void()> change)
        : Stack(ui::Axis::vertical, 6.0F), shows_(std::move(shows)) {
        const std::string& name = screen.info.name;
        set_accessible_name(name);
        set_padding(ui::Insets::all(10));
        preview_ = &emplace<ScreenPreview>();
        preview_->set_accessible_name("Picture on " + name);
        emplace<ui::Label>(name, ui::TextRole::heading);
        state_ = &emplace<ui::Label>("", ui::TextRole::small);
        problem_ = &emplace<ui::Label>("", ui::TextRole::caption);
        problem_->set_wrap(true);
        auto& row = emplace<ui::Stack>(ui::Axis::horizontal, 6.0F);
        show_ = &row.emplace<ui::Dropdown>(names_of(shows_));
        show_->set_accessible_name(name + " shows");
        show_->set_flex(1);
        show_->on_change([this, choose = std::move(choose)](usize index) {
            choice_.show = shows_[index];
            choose(choice_);
        });
        auto& button = row.emplace<ui::Button>("Change");
        button.set_accessible_name("Change " + name);
        button.set_tooltip("The layout, or remove the screen");
        button.on_click(std::move(change));
        update(screen);
    }

    /// Shows the new state.
    void update(const RoomScreen& screen) {
        choice_ = screen.choice;
        if (const auto found = std::ranges::find(shows_, choice_.show); found != shows_.end()) {
            show_->set_selected(static_cast<usize>(found - shows_.begin()));
        }
        preview_->set_zones(screen.zones);
        state_->set_text(state_text(screen.info));
        const auto& state = screen.info.state;
        problem_->set_text(state && !state->errors.empty() ? state->errors.front() : "");
        problem_->set_visible(!problem_->text().empty());
    }

    /// Gives the options of the list.
    [[nodiscard]] const std::vector<ScreenShow>& shows() const noexcept { return shows_; }
    /// Gives Role::group.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::group; }

protected:
    /// Paints the frame.
    void paint(ui::Painter& painter, ui::Context& ctx) const override {
        const ui::Theme& t = ctx.theme();
        painter.fill_rect(bounds(), t.colors.page, t.metrics.radius);
        painter.stroke_rect(bounds(), {t.colors.line, 1}, t.metrics.radius);
    }
    /// Cuts a long name at the edge.
    [[nodiscard]] bool clips_children() const noexcept override { return true; }

private:
    std::vector<ScreenShow> shows_;
    ScreenChoice choice_;
    ScreenPreview* preview_{nullptr};
    ui::Label* state_{nullptr};
    ui::Label* problem_{nullptr};
    ui::Dropdown* show_{nullptr};
};

/// Uses the words of the approved design.
const char* name_of(ScreenShow show) noexcept {
    switch (show) {
        case ScreenShow::song: return "Video and lyrics";
        case ScreenShow::lyrics: return "Lyrics only";
        case ScreenShow::video: return "Video only";
        case ScreenShow::playing: return "Now playing";
        case ScreenShow::name: return "Venue name";
        case ScreenShow::black: return "Black";
    }
    return "";
}

/// A screen that is off has no size and no temperature.
std::string state_text(const server::ScreenInfo& screen) {
    if (!screen.online) {
        return screen.last_seen_ms == 0 ? "Not connected yet" : "Off or not in the network";
    }
    std::string text = screen.current ? "Live" : "Loads the picture";
    if (const auto& state = screen.state) {
        if (state->width > 0) {
            text += " · " + std::to_string(state->width) + "×" + std::to_string(state->height);
        }
        if (state->temperature) {
            text += " · " + std::to_string(std::lround(*state->temperature)) + " °C";
        }
    }
    return text;
}

/// Builds the panels. The link calls the page on the UI thread only.
ScreensPage::ScreensPage(ui::Root& root, ui::Stack& column, app::Post post, RoomScreens& screens, Options options)
    : Page(root, post), options_(std::move(options)), link_(screens, std::move(post), options_.now) {
    column.set_gap(12);
    add_notices(column);
    build_screens(column);
    auto& row = column.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    build_message(row);
    build_room(row);
    show_view({});

    link_.on_view([this](const RoomView& view) { show_view(view); });
    link_.on_error([this](const Error& error) { show_failure(error); });
    link_.on_connection([this](const std::string& problem) {
        show_notice(ui::NoticeKind::warning, problem.empty() ? "" : "Cannot read the screens", problem);
    });
}

/// The pictures scroll, so that the page also works with many screens.
void ScreensPage::build_screens(ui::Stack& column) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    hint_ = &body->emplace<ui::Label>("");
    hint_->set_wrap(true);
    auto& scroll = body->emplace<ui::ScrollView>();
    scroll.set_flex(1);
    grid_ = &scroll.set_content(std::make_unique<ui::Grid>(tile_columns, 12.0F));

    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    const auto add_button = [this, &buttons](const char* text, std::function<void()> action) {
        auto& button = buttons.emplace<ui::Button>(text);
        button.on_click(std::move(action));
        screen_buttons_.push_back(&button);
        return &button;
    };
    buttons.emplace<ui::Button>("Add a screen", ui::ButtonKind::primary).on_click([this] { add_screen(); });
    buttons.emplace<ui::Spacer>();
    add_button("Show the same on all", [this] { change_screen({}); });
    black_ = add_button("Black on all", [this] {
        link_.edit([black = !view_.black](RoomScreens& screens) -> Result<void> {
            screens.set_black(black);
            return {};
        });
    });
    add_button("Show the names", [this] {
        link_.edit([ends = options_.now() + names_ms](RoomScreens& screens) -> Result<void> {
            screens.show_names(ends);
            return {};
        });
    });
    if (has_songs()) {
        test_ = add_button("Test the lyrics", [this] {
            link_.edit([start = !view_.testing, now = options_.now()](RoomScreens& screens) -> Result<void> {
                start ? screens.start_test(now) : screens.end_test();
                return {};
            });
        });
    }
    auto& panel = column.emplace<ui::Panel>("Screens in the room");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// A ready message fills the two fields, so that the staff can change it before it shows.
void ScreensPage::build_message(ui::Stack& row) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    auto& form = body->emplace<app::Form>(90.0F);
    std::vector<std::string> names;
    for (const ReadyMessage& m : ready_messages) {
        names.emplace_back(m.name);
    }
    form.add_choice("Ready text", std::move(names), 0).on_change([this](usize index) {
        message_->set_text(ready_messages[index].title);
        message_detail_->set_text(ready_messages[index].text);
    });
    message_ = &form.add_text("Message", "", "Last orders!");
    message_detail_ = &form.add_text("Second line", "", "The bar closes soon.");
    message_screen_ = &form.add_choice("On", {"All the screens"}, 0);
    message_time_ = &form.add_choice("For", texts_of(message_times), 1);
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    auto& send = buttons.emplace<ui::Button>("Show the message", ui::ButtonKind::primary);
    send.on_click([this] { send_message(); });
    screen_buttons_.push_back(&send);
    message_end_ = &buttons.emplace<ui::Button>("Remove the message");
    message_end_->on_click([this] {
        link_.edit([](RoomScreens& screens) -> Result<void> {
            screens.end_messages();
            return {};
        });
    });
    auto& panel = row.emplace<ui::Panel>("Message to the screens");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// The text of a problem stays here, because the video can come back later.
void ScreensPage::build_room(ui::Stack& row) {
    auto body = std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0F);
    auto& form = body->emplace<app::Form>(120.0F);
    venue_ = &form.add_text("Venue name", "", "Shows when a screen has no other picture");
    video_ = &add_video_field(form, "Video");
    backup_ = &add_video_field(form, "Second video");
    video_problem_ = &form.add_note("");
    video_problem_->set_wrap(true);
    auto& buttons = body->emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    buttons.emplace<ui::Button>("Save").on_click([this] { save_room(); });
    auto& panel = row.emplace<ui::Panel>("For all the screens");
    panel.set_body(std::move(body));
    panel.set_flex(1);
}

/// Writes the fields of the room only when the saved values changed, because a person can type in them now.
void ScreensPage::show_view(const RoomView& view) {
    if (view == view_ && !hint_->text().empty()) {
        return;
    }
    const RoomView old = std::exchange(view_, view);
    update_tiles();
    const bool any = !view_.screens.empty();
    for (ui::Button* button : screen_buttons_) {
        button->set_enabled(any);
    }
    black_->set_text(view_.black ? "End black" : "Black on all");
    if (test_ != nullptr) {
        test_->set_text(view_.testing ? "End the test" : "Test the lyrics");
    }
    message_end_->set_enabled(view_.message);

    const std::string waiting =
        view_.waiting == 1 ? "A new screen shows a code. Select \"Add a screen\" to use it."
                           : std::to_string(view_.waiting) + " new screens show a code. Select \"Add a screen\".";
    hint_->set_text(view_.waiting != 0 ? waiting
                    : any ? std::to_string(view_.screens.size()) + (view_.screens.size() == 1 ? " screen" : " screens")
                          : "There are no screens yet. Start DeckCast Screen on the computer at the TV, for example a "
                            "Raspberry Pi. When it shows a code, select \"Add a screen\".");

    if (view_.room != old.room) {
        venue_->set_text(view_.room.name);
        video_->set_text(view_.room.video);
        backup_->set_text(view_.room.backup);
    }
    video_problem_->set_text(view_.problem.empty() ? "The second video plays while the first one is lost."
                                                   : view_.problem);

    const auto had = [&old](const RoomScreen& s) {
        return std::ranges::any_of(old.screens, [&s](const RoomScreen& o) { return o.info.id == s.info.id; });
    };
    if (!new_name_.empty() &&
        std::ranges::any_of(view_.screens, [&](const RoomScreen& s) { return s.info.name == new_name_ && !had(s); })) {
        show_notice(ui::NoticeKind::success, "The screen \"" + std::exchange(new_name_, {}) + "\" is ready");
    }
    relayout();
}

/// Keeps the tiles while the screens are the same, so that an open list stays open.
void ScreensPage::update_tiles() {
    bool same = tiles_.size() == view_.screens.size();
    for (usize i = 0; same && i < tiles_.size(); ++i) {
        const RoomScreen& s = view_.screens[i];
        same = tiles_[i]->accessible_name() == s.info.name &&
               std::ranges::find(tiles_[i]->shows(), s.choice.show) != tiles_[i]->shows().end();
    }
    if (same) {
        for (usize i = 0; i < tiles_.size(); ++i) {
            tiles_[i]->update(view_.screens[i]);
        }
        return;
    }
    grid_->clear_children();
    tiles_.clear();
    std::vector<std::string> names{"All the screens"};
    for (const RoomScreen& s : view_.screens) {
        const std::string& name = s.info.name;
        names.push_back(name);
        tiles_.push_back(&grid_->emplace<ScreenTile>(
            s, shows_with(s.choice.show),
            [this, name](const ScreenChoice& choice) {
                link_.edit([name, choice](RoomScreens& screens) { return screens.choose(name, choice); });
            },
            [this, name] { change_screen(name); }));
    }
    message_screen_->set_options(std::move(names));
}

/// All the changes have the same title.
void ScreensPage::show_failure(const Error& error) {
    show_notice(ui::NoticeKind::error, "The change was not saved", error.message);
}

/// The dialog closes at once, because the pairing needs some tenths of a second. A failure opens it again.
void ScreensPage::add_screen(const std::string& code, const std::string& name, const std::string& problem) {
    auto dialog = std::make_unique<app::FormDialog>("Add a screen", 480.0F, "Add the screen");
    app::Form& form = dialog->form();
    auto& code_field = form.add_text("Code", code, "K7QM-3XPD");
    auto& name_field = form.add_text("Name", name, "Bar screen");
    form.add_note("The new screen shows the code. Use the name of an old screen to put the new one in its place.")
        .set_wrap(true);
    dialog->show_problem(problem);
    dialog->on_save([this, &code_field, &name_field]() -> std::string {
        const std::string typed = code_field.text();
        const std::string new_name = name_field.text();
        if (typed.empty()) {
            return "Type the code that the screen shows.";
        }
        if (new_name.empty()) {
            return "Type a name, for example Bar screen.";
        }
        new_name_ = new_name;
        show_notice(ui::NoticeKind::info, "The program connects to the screen \"" + new_name + "\"");
        // The new screen shows its name for some seconds, because it can have no other picture yet.
        link_.edit(
            [typed, new_name, ends = options_.now() + names_ms](RoomScreens& screens) {
                auto paired = screens.pair(typed, new_name);
                if (paired) {
                    screens.send({new_name, "This screen is ready"}, new_name, ends);
                }
                return paired;
            },
            [this, typed, new_name](const Error& error) {
                new_name_.clear();
                show_notice(ui::NoticeKind::info, "");
                add_screen(typed, new_name,
                           error.code == ErrorCode::not_found
                               ? "No screen shows this code. Look at the screen again, because the code changes "
                                 "after 5 minutes."
                               : error.message);
            });
        return {};
    });
    open_dialog(std::move(dialog));
}

/// The fields of the layout are there only in a program with songs.
void ScreensPage::change_screen(const std::string& name) {
    const bool all = name.empty();
    const auto found =
        std::ranges::find_if(view_.screens, [&](const RoomScreen& s) { return all || s.info.name == name; });
    if (found == view_.screens.end()) {
        return;
    }
    const ScreenChoice choice = found->choice;
    const s64 id = found->info.id;
    auto dialog = std::make_unique<app::FormDialog>(all ? "Show the same on all" : "Change " + name);
    app::Form& form = dialog->form();
    const auto shows = shows_with(choice.show);
    auto& show = form.add_choice("It shows", names_of(shows),
                                 static_cast<usize>(std::ranges::find(shows, choice.show) - shows.begin()));
    ui::Dropdown* layout = nullptr;
    ui::Dropdown* corner = nullptr;
    ui::Dropdown* size = nullptr;
    if (has_songs()) {
        form.add_heading("Video and lyrics");
        layout = &form.add_choice("Layout", texts_of(layouts), index_of(layouts, choice.karaoke.layout));
        corner = &form.add_choice("Small window", texts_of(corners), index_of(corners, choice.karaoke.corner));
        size = &form.add_choice("Its size", texts_of(window_sizes), nearest_size(choice.karaoke.window_width));
    }
    dialog->on_save([=, this, &show]() -> std::string {
        ScreenChoice changed = choice;
        changed.show = shows[show.selected()];
        if (layout != nullptr) {
            changed.karaoke.layout = layouts[layout->selected()].value;
            changed.karaoke.corner = corners[corner->selected()].value;
            changed.karaoke.window_width = window_sizes[size->selected()].value;
        }
        link_.edit(
            [=](RoomScreens& screens) { return all ? screens.choose_all(changed) : screens.choose(name, changed); });
        return {};
    });
    if (!all) {
        dialog->on_remove([this, id] { link_.edit([id](RoomScreens& screens) { return screens.remove(id); }); });
    }
    open_dialog(std::move(dialog));
}

/// The first line of the list is "All the screens".
void ScreensPage::send_message() {
    if (message_->text().empty()) {
        show_notice(ui::NoticeKind::warning, "Type a message first");
        return;
    }
    show_notice(ui::NoticeKind::info, "");
    const usize screen = message_screen_->selected();
    const std::string name = screen == 0 ? std::string() : message_screen_->options()[screen];
    const s64 time = message_times[message_time_->selected()].value;
    const s64 ends = time == 0 ? 0 : options_.now() + time;
    link_.edit([message = client::TextContent{message_->text(), message_detail_->text()}, name,
                ends](RoomScreens& screens) -> Result<void> {
        screens.send(message, name, ends);
        return {};
    });
}

/// A video that cannot open is not a failure: the view gives the reason.
void ScreensPage::save_room() {
    link_.edit([room = RoomSettings{venue_->text(), video_->text(), backup_->text()}](RoomScreens& screens) {
        return screens.set_room(room);
    });
}

/// Looks for the choice that has the layouts.
bool ScreensPage::has_songs() const {
    return std::ranges::find(options_.shows, ScreenShow::song) != options_.shows.end();
}

/// Adds the present choice at the end.
std::vector<ScreenShow> ScreensPage::shows_with(ScreenShow present) const {
    auto shows = options_.shows;
    if (std::ranges::find(shows, present) == shows.end()) {
        shows.push_back(present);
    }
    return shows;
}

}  // namespace dc::venue_ui

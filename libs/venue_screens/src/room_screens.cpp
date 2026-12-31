// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_screens/room_screens.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/server/live.hpp>

#include <algorithm>
#include <utility>

namespace dc::venue_screens {

namespace {

/// Makes the media of a text of the staff: a stream address, or a file that the desk lends. An empty text gives no
/// media.
Result<std::optional<client::ScreenMedia>> media_of(server::ScreenDesk& desk, const std::string& text) {
    if (text.empty()) {
        return std::optional<client::ScreenMedia>();
    }
    if (text.find("://") == std::string::npos) {
        auto shared = desk.share_file(path_from_utf8(text));
        return shared ? Result<std::optional<client::ScreenMedia>>(std::move(shared).value()) : shared.error();
    }
    auto stream = client::screen_media(text);
    return stream ? Result<std::optional<client::ScreenMedia>>(std::move(stream))
                  : fail(ErrorCode::invalid_argument, "A screen cannot open the address \"" + text + "\".");
}

}  // namespace

/// Reads nothing before load().
RoomScreens::RoomScreens(server::ScreenDesk& desk, std::unique_ptr<ScreenStore> store, ScreenChoice first)
    : desk_(desk), store_(std::move(store)), first_(first) {}

/// Opens the videos after the read, so that a missing file does not stop the start.
Result<void> RoomScreens::load() {
    auto choices = store_->choices();
    if (!choices) {
        return choices.error();
    }
    const auto room = store_->room();
    if (!room) {
        return room.error();
    }
    {
        const std::lock_guard lock(mutex_);
        choices_ = std::move(choices).value();
    }
    open_videos(room.value());
    const auto screens = refresh();
    return screens ? Result<void>{} : screens.error();
}

/// The desk finds the file or gives the reason. The backup has a use only with a video.
void RoomScreens::open_videos(const RoomSettings& room) {
    const auto video = media_of(desk_, room.video);
    const auto backup = media_of(desk_, room.backup);
    const std::lock_guard lock(mutex_);
    room_ = room;
    scene_.name = room.name;
    scene_.video.reset();
    problem_ = !video ? video.error().message : !backup ? backup.error().message : "";
    if (const auto main = video ? video.value() : std::nullopt) {
        scene_.video = client::VideoContent{*main, backup ? backup.value() : std::nullopt};
    } else if (backup && backup.value()) {
        scene_.video = client::VideoContent{*backup.value(), std::nullopt};
    }
}

/// The desk reads the database, so the lock comes later.
Result<std::vector<server::ScreenInfo>> RoomScreens::refresh() {
    auto screens = desk_.screens();
    if (!screens) {
        return screens;
    }
    const std::lock_guard lock(mutex_);
    known_.clear();
    for (const server::ScreenInfo& s : screens.value()) {
        known_.push_back({s.id, s.name});
    }
    std::erase_if(sent_, [this](const auto& sent) {
        return std::ranges::none_of(known_, [&sent](const Known& k) { return k.id == sent.first; });
    });
    send_changes();
    return screens;
}

/// The new screen gets its picture from refresh().
Result<void> RoomScreens::pair(std::string_view code, const std::string& name) {
    if (const auto paired = desk_.pair(code, name); !paired) {
        return paired.error();
    }
    const auto screens = refresh();
    return screens ? Result<void>{} : screens.error();
}

/// Finds the name before the desk forgets it.
Result<void> RoomScreens::remove(s64 screen) {
    std::string name;
    {
        const std::lock_guard lock(mutex_);
        const auto found = std::ranges::find(known_, screen, &Known::id);
        name = found != known_.end() ? found->name : "";
    }
    if (auto removed = desk_.remove(screen); !removed) {
        return removed;
    }
    if (auto forgotten = store_->forget(name); !forgotten) {
        return forgotten;
    }
    {
        const std::lock_guard lock(mutex_);
        choices_.erase(name);
        messages_.erase(name);
    }
    const auto screens = refresh();
    return screens ? Result<void>{} : screens.error();
}

/// Writes first: when the database fails, the page and the screen keep the old choice.
Result<void> RoomScreens::choose(const std::string& screen, const ScreenChoice& choice) {
    if (auto saved = store_->save(screen, choice); !saved) {
        return saved;
    }
    const std::lock_guard lock(mutex_);
    choices_[screen] = choice;
    send_changes();
    return {};
}

/// Uses one transaction, so that a failure changes no screen.
Result<void> RoomScreens::choose_all(const ScreenChoice& choice) {
    std::vector<Known> all;
    {
        const std::lock_guard lock(mutex_);
        all = known_;
    }
    auto batch = db::Batch::begin(store_->connection());
    if (!batch) {
        return batch.error();
    }
    for (const Known& screen : all) {
        if (auto saved = store_->save(screen.name, choice); !saved) {
            return saved;
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done;
    }
    const std::lock_guard lock(mutex_);
    for (const Known& screen : all) {
        choices_[screen.name] = choice;
    }
    send_changes();
    return {};
}

/// Opens the videos after the write.
Result<void> RoomScreens::set_room(const RoomSettings& room) {
    if (auto saved = store_->save_room(room); !saved) {
        return saved;
    }
    open_videos(room);
    const std::lock_guard lock(mutex_);
    send_changes();
    return {};
}

/// Removes what is over before it reads the screens, so that the view has the new pictures.
Result<RoomView> RoomScreens::view(s64 now_ms) {
    {
        const std::lock_guard lock(mutex_);
        if (for_all_ && for_all_->over(now_ms)) {
            for_all_.reset();
        }
        std::erase_if(messages_, [now_ms](const auto& m) { return m.second.over(now_ms); });
        if (now_ms >= names_end_ms_) {
            names_end_ms_ = 0;
        }
        if (test_ && now_ms >= test_ends_ms_) {
            stop_test();
        }
    }
    auto screens = refresh();
    if (!screens) {
        return screens.error();
    }
    RoomView view;
    view.waiting = desk_.waiting().size();
    const std::lock_guard lock(mutex_);
    for (server::ScreenInfo& info : screens.value()) {
        RoomScreen screen{std::move(info), {}, {}};
        screen.choice = choice_of(screen.info.name);
        screen.zones = zones_of(screen.info.name);
        view.screens.push_back(std::move(screen));
    }
    view.room = room_;
    view.problem = problem_;
    view.message = for_all_.has_value() || !messages_.empty();
    view.testing = test_.has_value();
    view.black = black_;
    return view;
}

/// A song of the program is more important than the test.
void RoomScreens::set_lyrics(std::optional<client::ZoneContent> lyrics, std::vector<client::ScreenMedia> prepare) {
    const std::lock_guard lock(mutex_);
    stop_test();
    scene_.lyrics = std::move(lyrics);
    scene_.prepare = std::move(prepare);
    send_changes();
}

/// Changes only the screens that show it.
void RoomScreens::set_playing(std::optional<client::TextContent> playing) {
    const std::lock_guard lock(mutex_);
    scene_.playing = std::move(playing);
    send_changes();
}

/// The song and the choices stay as they are below the quiz.
void RoomScreens::set_quiz(std::optional<client::ZoneContent> quiz) {
    const std::lock_guard lock(mutex_);
    quiz_ = std::move(quiz);
    send_changes();
}

/// Keeps the time for the end of the test song.
void RoomScreens::set_song(const client::SongTime& song) {
    const std::lock_guard lock(mutex_);
    song_ = song;
    if (!test_) {
        desk_.set_song(song);
    }
}

/// A message for all the screens replaces the messages of single screens.
void RoomScreens::send(const client::TextContent& message, const std::string& screen, s64 ends_ms) {
    const std::lock_guard lock(mutex_);
    if (screen.empty()) {
        messages_.clear();
        for_all_ = Message{message, ends_ms};
    } else {
        messages_.insert_or_assign(screen, Message{message, ends_ms});
    }
    send_changes();
}

/// Removes both types.
void RoomScreens::end_messages() {
    const std::lock_guard lock(mutex_);
    for_all_.reset();
    messages_.clear();
    send_changes();
}

/// The names cover the messages, which come back after them.
void RoomScreens::show_names(s64 ends_ms) {
    const std::lock_guard lock(mutex_);
    names_end_ms_ = ends_ms;
    send_changes();
}

/// Keeps the messages, whose time goes on.
void RoomScreens::set_black(bool black) {
    const std::lock_guard lock(mutex_);
    black_ = black;
    send_changes();
}

/// The screens get the time first, so that the first line does not jump.
void RoomScreens::start_test(s64 now_ms) {
    const std::lock_guard lock(mutex_);
    test_ = client::ZoneContent(test_lyrics());
    test_ends_ms_ = now_ms + static_cast<s64>(test_song_seconds * 1000.0);
    desk_.set_song({0.0, server::live_time_ns(), 1.0});
    send_changes();
}

/// Sends the usual pictures.
void RoomScreens::end_test() {
    const std::lock_guard lock(mutex_);
    stop_test();
    send_changes();
}

/// Does nothing when no test plays.
void RoomScreens::stop_test() {
    if (test_) {
        test_.reset();
        desk_.set_song(song_);
    }
}

/// A screen with no choice shows the same as a new one.
const ScreenChoice& RoomScreens::choice_of(const std::string& screen) const {
    const auto found = choices_.find(screen);
    return found != choices_.end() ? found->second : first_;
}

/// Looks for each source in the order of its priority.
std::vector<client::ScreenZone> RoomScreens::zones_of(const std::string& screen) const {
    if (names_end_ms_ != 0) {
        return full_screen(client::TextContent{screen, scene_.name});
    }
    if (black_) {
        return {};
    }
    if (const auto found = messages_.find(screen); found != messages_.end()) {
        return full_screen(found->second.text);
    }
    if (for_all_) {
        return full_screen(for_all_->text);
    }
    if (quiz_ && choice_of(screen).show != ScreenShow::black) {
        return full_screen(*quiz_);
    }
    if (!test_) {
        return screen_zones(choice_of(screen), scene_);
    }
    RoomScene scene = scene_;
    scene.lyrics = test_;
    return screen_zones(choice_of(screen), scene);
}

/// Compares with the last picture, because a view each second must not make network traffic.
void RoomScreens::send_changes() {
    for (const Known& screen : known_) {
        client::ScreenLayout layout{0, zones_of(screen.name), scene_.prepare};
        const auto sent = sent_.find(screen.id);
        if (sent == sent_.end() || sent->second != layout) {
            desk_.show(screen.id, layout);
            sent_.insert_or_assign(screen.id, std::move(layout));
        }
    }
}

}  // namespace dc::venue_screens

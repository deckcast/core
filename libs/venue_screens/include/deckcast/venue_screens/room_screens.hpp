// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The screens of the room: joins the choices of the staff, the song of the program and the messages, and sends each
/// screen its picture.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/client/screen_message.hpp>
#include <deckcast/server/screen_desk.hpp>
#include <deckcast/venue_screens/screen_show.hpp>
#include <deckcast/venue_screens/screen_store.hpp>

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::venue_screens {

/// One screen and its picture.
struct RoomScreen {
    server::ScreenInfo info;                ///< The ID, the name and the state.
    ScreenChoice choice;                    ///< What the staff selected.
    std::vector<client::ScreenZone> zones;  ///< The picture now, with the messages.

    /// Compares all members.
    [[nodiscard]] bool operator==(const RoomScreen&) const = default;
};

/// All that a page of the screens shows.
struct RoomView {
    std::vector<RoomScreen> screens;  ///< The screens in the order of their pairing.
    usize waiting{0};                 ///< The number of new screens that show a code.
    RoomSettings room;                ///< The settings of the room.
    std::string problem;              ///< Why a video of the room cannot show, or an empty text.
    bool message{false};              ///< A message of the staff is on a screen.
    bool testing{false};              ///< The test song plays.
    bool black{false};                ///< All the screens are black.

    /// Compares all members.
    [[nodiscard]] bool operator==(const RoomView&) const = default;
};

/// Decides what each screen shows, and sends a picture only when it changes.
///
/// Five things can give the picture of a screen. The first one that is there wins: the name of the screen (see
/// show_names()), the black picture of set_black(), a message of the staff, the quiz of set_quiz(), and the choice for
/// the screen. A screen with the choice ScreenShow::black does not show the quiz.
///
/// The functions with a Result use the database or a file. Call them from one thread at a time, and not from the
/// thread of the window. All the other functions are safe on each thread and are fast.
class RoomScreens {
public:
    /// Keeps the parts. The desk must live longer. first is the choice for a screen that has none.
    RoomScreens(server::ScreenDesk& desk, std::unique_ptr<ScreenStore> store, ScreenChoice first);

    /// Reads the choices and sends the pictures. Call it one time, before the other functions.
    [[nodiscard]] Result<void> load();

    /// Pairs the screen that shows a code. A screen that had the name before is replaced, and the new one gets its
    /// choice. Gives ErrorCode::not_found when no screen shows the code.
    [[nodiscard]] Result<void> pair(std::string_view code, const std::string& name);
    /// Removes a screen and forgets its choice.
    [[nodiscard]] Result<void> remove(s64 screen);
    /// Changes what one screen shows.
    [[nodiscard]] Result<void> choose(const std::string& screen, const ScreenChoice& choice);
    /// Changes what all the screens show.
    [[nodiscard]] Result<void> choose_all(const ScreenChoice& choice);
    /// Changes the settings of the room. A video that cannot open is saved too, because its drive can come back. Only
    /// RoomView::problem tells it.
    [[nodiscard]] Result<void> set_room(const RoomSettings& room);
    /// Ends the messages whose time is over, and gives the view. Call it each second.
    [[nodiscard]] Result<RoomView> view(s64 now_ms);
    /// Gives the connection of the choices, for db::StoreLink.
    [[nodiscard]] db::Connection& connection() noexcept { return store_->connection(); }

    /// Shows the lyrics of a song, its CD+G graphics or its karaoke video. No value ends the song. prepare has the
    /// files of the next song. It ends the test song.
    void set_lyrics(std::optional<client::ZoneContent> lyrics, std::vector<client::ScreenMedia> prepare = {});
    /// Changes the text for ScreenShow::playing.
    void set_playing(std::optional<client::TextContent> playing);
    /// Shows a question or a text of the quiz on the full screen, in place of the choices. No value ends the quiz.
    void set_quiz(std::optional<client::ZoneContent> quiz);
    /// Tells the screens that the song starts, stops or jumps.
    void set_song(const client::SongTime& song);

    /// Shows a message on one screen, or on all the screens when the name is empty. It ends at a time in ms since 1970,
    /// or with end_messages() when the time is 0.
    void send(const client::TextContent& message, const std::string& screen, s64 ends_ms);
    /// Removes the messages from all the screens.
    void end_messages();
    /// Shows its name on each screen until a time.
    void show_names(s64 ends_ms);

    /// Makes all the screens black, or shows their pictures again. The choices do not change.
    void set_black(bool black);

    /// Starts the test song, so that the staff can check the layouts with no singer.
    void start_test(s64 now_ms);
    /// Ends the test song. The screens show the song of the program again.
    void end_test();

private:
    /// A message with the time of its end.
    struct Message {
        client::TextContent text;
        s64 ends_ms{0};

        /// Tells if the message is over.
        [[nodiscard]] bool over(s64 now_ms) const noexcept { return ends_ms != 0 && now_ms >= ends_ms; }
    };

    /// A screen that the desk knows.
    struct Known {
        s64 id{0};
        std::string name;
    };

    /// Opens the videos of the room, and keeps the reason when one cannot open.
    void open_videos(const RoomSettings& room);
    /// Reads the list of the screens from the desk, then sends the pictures.
    [[nodiscard]] Result<std::vector<server::ScreenInfo>> refresh();

    // The caller of these functions has the lock.

    /// Gives the choice for a screen.
    [[nodiscard]] const ScreenChoice& choice_of(const std::string& screen) const;
    /// Gives the picture of a screen.
    [[nodiscard]] std::vector<client::ScreenZone> zones_of(const std::string& screen) const;
    /// Sends the pictures that are different from the last ones.
    void send_changes();
    /// Ends the test song and gives the time of the usual song back.
    void stop_test();

    server::ScreenDesk& desk_;
    std::unique_ptr<ScreenStore> store_;
    ScreenChoice first_;

    mutable std::mutex mutex_;  ///< Protects all the members below. The lock of the desk comes after it.
    ScreenChoices choices_;
    RoomSettings room_;
    std::string problem_;
    RoomScene scene_;
    client::SongTime song_;
    std::optional<client::ZoneContent> test_;  ///< The lyrics of the test song while it plays.
    s64 test_ends_ms_{0};
    std::optional<Message> for_all_;
    std::map<std::string, Message, std::less<>> messages_;
    std::optional<client::ZoneContent> quiz_;  ///< The quiz while it runs.
    s64 names_end_ms_{0};                      ///< The end of the names, or 0.
    bool black_{false};
    std::vector<Known> known_;
    std::map<s64, client::ScreenLayout> sent_;  ///< The last picture of each screen, by its ID.
};

}  // namespace dc::venue_screens

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The messages between a program and its screens. The program sends the complete picture of a screen as a list of
/// zones, and the time of the song. The screen sends its state. See docs/modules/client.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dc::client {

/// The path of the live route for the screens.
inline constexpr std::string_view screen_live_path = "/api/v1/screens/live";
/// The start of the path of the files that a program lends to its screens. The ID of the file comes after it.
inline constexpr std::string_view screen_files_path = "/api/v1/screens/files/";

/// Where a screen finds a video or a file.
enum class MediaPlace : u8 {
    stream,   ///< An address on the network, for example "udp://239.1.1.1:5000".
    program,  ///< A file that the program lends. The screen copies it first. The value is the ID and the extension.
    screen,   ///< A file on the card of the screen, by its name with no folder.
};

/// A video or a file for a screen.
struct ScreenMedia {
    MediaPlace place{MediaPlace::stream};  ///< Where it is.
    std::string value;                     ///< The address, the ID with the extension, or the name of the file.

    /// Compares both members.
    [[nodiscard]] bool operator==(const ScreenMedia&) const = default;
};

/// Reads the text of a person: a text with "://" is a stream, and all other text is a file on the screen. Gives no
/// value for a text that a screen does not permit.
[[nodiscard]] std::optional<ScreenMedia> screen_media(std::string_view text);

/// Tells if a screen can use the media. A stream has one of the protocols udp, rtp, srt, http and https. A file has a
/// name with no folder. A program with a mistake thus cannot open other files of the screen.
[[nodiscard]] bool is_permitted(const ScreenMedia& media);

/// A video that plays at its own speed: a live stream, or a file in a loop.
struct VideoContent {
    ScreenMedia video;                  ///< The video.
    std::optional<ScreenMedia> backup;  ///< The video that plays while the first one is lost.

    /// Compares all members.
    [[nodiscard]] bool operator==(const VideoContent&) const = default;
};

/// A file that follows the time of the song: a karaoke video, or the graphics of a CD+G disc (".cdg").
struct SongFileContent {
    ScreenMedia file;  ///< The file.

    /// Compares all members.
    [[nodiscard]] bool operator==(const SongFileContent&) const = default;
};

/// One word of the lyrics.
struct ScreenWord {
    std::string text;  ///< The word, with no spaces.
    f64 start{0.0};    ///< When the word starts, in seconds of the song.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenWord&) const = default;
};

/// One line of the lyrics.
struct ScreenLyricLine {
    std::vector<ScreenWord> words;  ///< The words in their order.
    f64 end{0.0};                   ///< When the line ends, in seconds of the song.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenLyricLine&) const = default;
};

/// The lyrics of the song. The screen draws them.
struct LyricsContent {
    std::vector<ScreenLyricLine> lines;  ///< The lines in the order of their time.

    /// Compares all members.
    [[nodiscard]] bool operator==(const LyricsContent&) const = default;
};

/// A message for the room.
struct TextContent {
    std::string title;  ///< The large text.
    std::string text;   ///< The text below it. It can be empty.

    /// Compares all members.
    [[nodiscard]] bool operator==(const TextContent&) const = default;
};

/// The most answers of a question.
inline constexpr usize max_choices = 4;

/// A question of a quiz. The screen draws it, and moves the count-down with the shared clock (live_time_ns()). Before
/// the question opens, the screen shows only the title and the seconds.
struct QuestionContent {
    std::string title;                 ///< The small text at the top, for example "Question 3 of 10".
    std::string text;                  ///< The question.
    std::vector<std::string> choices;  ///< The answers, max_choices at most.
    s64 opens_ns{0};                   ///< When the question opens, on the shared clock.
    s64 closes_ns{0};                  ///< When the time to answer is over, on the shared clock.
    std::optional<u32> right{};        ///< The index of the right answer. No value keeps it a secret.
    std::vector<u32> counts{};         ///< The number of guests for each answer. It shows with the right answer.

    /// Compares all members.
    [[nodiscard]] bool operator==(const QuestionContent&) const = default;
};

/// What a zone shows.
using ZoneContent = std::variant<VideoContent, SongFileContent, LyricsContent, TextContent, QuestionContent>;

/// The place in its area where a picture goes that does not fill the area.
enum class ZoneAnchor : u8 { center, top_left, top_right, bottom_left, bottom_right };

/// A rectangle in parts of the screen: 0 is the left or top edge, and 1 is the right or bottom edge.
struct ZoneArea {
    f64 x{0.0};       ///< The left edge.
    f64 y{0.0};       ///< The top edge.
    f64 width{1.0};   ///< The width.
    f64 height{1.0};  ///< The height.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ZoneArea&) const = default;
};

/// Where a zone is. The picture keeps its shape and gets the largest size that fits in the area.
struct ZonePlace {
    ZoneArea area;                          ///< The area.
    ZoneAnchor anchor{ZoneAnchor::center};  ///< Where the picture is in the area.
    f64 margin{0.0};   ///< The space between the picture and the corner of its anchor, as a part of the screen height.
    f64 shape{0.0};    ///< The shape (width / height) of a picture that can have any shape. 0 fills the area.
    bool grow{false};  ///< The zone fills the screen while no other zone with this mark has a picture.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ZonePlace&) const = default;
};

/// One zone of a screen.
struct ScreenZone {
    ZonePlace place;      ///< Where it is.
    ZoneContent content;  ///< What it shows.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenZone&) const = default;
};

/// The most zones of one screen, and the most files to prepare.
inline constexpr usize max_zones = 16;

/// The complete picture of a screen. It replaces the picture before it. A zone whose content does not change continues
/// with no break, also when its place changes.
struct ScreenLayout {
    u64 number{0};                  ///< A number that the screen gives back in its state.
    std::vector<ScreenZone> zones;  ///< The zones from the bottom to the top.
    /// The files of the program that a later layout needs, for example the video of the next song. The screen copies
    /// them now, so that the later layout starts at once.
    std::vector<ScreenMedia> prepare{};

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenLayout&) const = default;
};

/// The time of the song. The program sends it when the song starts, stops or jumps, and not in between.
struct SongTime {
    f64 position{0.0};  ///< The position in the song in seconds, at the time at_ns.
    s64 at_ns{0};       ///< The time of the shared clock (LiveLink::clock(), live_time_ns()).
    f64 speed{0.0};     ///< 1 for the normal speed, and 0 for a song that does not play.

    /// Gives the position at a different time.
    [[nodiscard]] f64 position_at(s64 time_ns) const noexcept {
        return position + static_cast<f64>(time_ns - at_ns) / 1e9 * speed;
    }

    /// Compares all members.
    [[nodiscard]] bool operator==(const SongTime&) const = default;
};

/// What a screen tells about itself, each 10 seconds and after a change.
struct ScreenState {
    u64 layout{0};                    ///< The number of the layout that it shows.
    std::string version;              ///< The version of the player.
    int width{0};                     ///< The size of the picture in pixels.
    int height{0};                    ///< The height in pixels.
    f64 frames_per_second{0.0};       ///< The frames that changed in the last period.
    u64 frames_skipped{0};            ///< The video frames that came too late since the start.
    std::optional<f64> temperature;   ///< The temperature of the chip in degrees Celsius.
    std::optional<f64> load;          ///< The load of the processor in the last minute. 1 is one busy core.
    std::vector<std::string> errors;  ///< The problems now, for example a video that is lost.

    /// Compares all members.
    [[nodiscard]] bool operator==(const ScreenState&) const = default;
};

/// Writes the messages as JSON. A text that is not correct UTF-8 gets replacement characters.
[[nodiscard]] std::string to_message(const ScreenLayout& layout);
/// Writes the time of the song.
[[nodiscard]] std::string to_message(const SongTime& song);
/// Writes the state of a screen.
[[nodiscard]] std::string to_message(const ScreenState& state);

/// A message from the program. No value is a message of a newer version, which the screen does not know.
using ScreenMessage = std::variant<std::monostate, ScreenLayout, SongTime>;

/// Reads a message of the program. A zone with a content that this version does not know is left out, so that an old
/// screen shows the other zones. Gives ErrorCode::parse for a message that is not correct.
[[nodiscard]] Result<ScreenMessage> read_screen_message(std::string_view message);

/// Reads the state of a screen. Gives ErrorCode::parse for a different message.
[[nodiscard]] Result<ScreenState> read_screen_state(std::string_view message);

}  // namespace dc::client

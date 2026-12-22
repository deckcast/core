// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The project of an SACD album (Dub milestone 8, step 5): the album, its discs, the two audio areas of a disc
/// (stereo and multi-channel), the clips that make the audio of an area, the tracks and their index points, the text
/// channels and their text, the genres, the dates and the ISRCs. The project holds file paths and times only; it
/// reads no audio. The data model and the limits come from the rules sheet of the dub-re-psa reference design
/// (MECHANICS.md, "Data model").
///
/// Times are in SACD frames: 75 frames in one second, as on the disc. A time code is "mmm:ss:ff".

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/fade.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::sacd {

/// The number of SACD frames in one second.
inline constexpr u64 kFramesPerSecond = 75;
/// The longest time of an area: 255:59:74.
inline constexpr u64 kMaxAreaFrames = 1'151'999;
/// The most text channels of an album.
inline constexpr usize kMaxTextChannels = 8;
/// The most tracks in an area.
inline constexpr usize kMaxTracks = 255;
/// The most index points in a track, after the start of the track (index 1).
inline constexpr usize kMaxIndexes = 254;
/// The most text items of a track in one text channel.
inline constexpr usize kMaxTextItems = 10;

/// The character set of a text channel.
enum class CharacterSet {
    none,           ///< Text not available.
    ascii,          ///< ASCII (ISO 646).
    latin1,         ///< Latin (ISO 8859-1).
    japanese,       ///< Japanese (RIS 506, music Shift-JIS).
    korean,         ///< Korean (KSC 5601).
    chinese_gb,     ///< Chinese (GB 2312).
    chinese_big5,   ///< Chinese (Big5).
    latin1_escape,  ///< ISO 8859-1 with escape codes.
};

/// One text channel: the character set and the language of the text in it.
struct TextChannel {
    CharacterSet charset{CharacterSet::latin1};  ///< The character set.
    std::string language;                        ///< The ISO 639 code of two lower-case letters, or empty.
    /// Compares all fields.
    friend bool operator==(const TextChannel&, const TextChannel&) = default;
};

/// The kind of a text item.
enum class TextType {
    title,       ///< The title.
    performer,   ///< The name of the performer.
    songwriter,  ///< The name of the songwriter.
    composer,    ///< The name of the composer.
    arranger,    ///< The name of the arranger.
    message,     ///< A message of the content provider.
    extra,       ///< An extra message.
};

/// One text item. The text is UTF-8 in the project. The image writer changes it to the character set of its channel.
struct TextItem {
    TextType type{TextType::title};  ///< The kind of text.
    bool phonetic{false};            ///< True for the phonetic form of the text (how to say it).
    std::string text;                ///< The text.
    /// Compares all fields.
    friend bool operator==(const TextItem&, const TextItem&) = default;
};

/// The text items of each text channel. Entry n holds the items of channel n; a missing entry has no items.
using Texts = std::vector<std::vector<TextItem>>;

/// The genre table that a genre uses.
enum class GenreTable {
    none,      ///< Table not used.
    general,   ///< The general genre table: index 1 to 29.
    japanese,  ///< The Japanese genre table: codes 110 to 990.
};

/// A genre.
struct Genre {
    GenreTable table{GenreTable::none};  ///< The table.
    u16 index{0};                        ///< The index or the code in the table. 0 when the table is not used.
    /// Compares all fields.
    friend bool operator==(const Genre&, const Genre&) = default;
};

/// A date. All fields are 0 (no date), or none is 0.
struct Date {
    u16 year{0};  ///< The year, for example 2026.
    u8 month{0};  ///< The month, 1 to 12.
    u8 day{0};    ///< The day, 1 to 31.
    /// Compares all fields.
    friend bool operator==(const Date&, const Date&) = default;
};

/// The kind of an audio area.
enum class AreaKind {
    stereo,        ///< 2 channel stereo.
    stereo_extra,  ///< Stereo with extra data.
    five,          ///< 5 channels (ITU).
    six,           ///< 6 channels (ITU and LFE).
};

/// Gives the number of audio channels of an area kind: 2, 5 or 6.
[[nodiscard]] u32 area_channels(AreaKind kind) noexcept;

/// Tells if an area kind is a multi-channel area.
[[nodiscard]] bool is_multichannel(AreaKind kind) noexcept;

/// The channel groups of a track that have audio.
struct ChannelGroups {
    bool front{true};      ///< LF and RF.
    bool surround{false};  ///< LS and RS.
    bool center{false};    ///< C.
    bool lfe{false};       ///< LFE.
    /// Compares all fields.
    friend bool operator==(const ChannelGroups&, const ChannelGroups&) = default;
};

/// Gives the channel groups that an area kind has: front only for stereo, front, surround and centre for 5 channels,
/// and all groups for 6 channels.
[[nodiscard]] ChannelGroups area_groups(AreaKind kind) noexcept;

/// One clip of the audio of an area: a part of a DSD file (DSF or DSDIFF) or a PCM file (WAV, FLAC and so on). The
/// clips of an area follow each other without a gap. A cut of a DSD file on frames keeps the DSD bits; a gain or a
/// fade changes only its frames (through DXD). A PCM file goes through PCM to DSD.
struct Clip {
    u64 id{0};                                          ///< A number that stays the same while the project is open.
    std::string file;                                   ///< The path of the audio file.
    u64 source_start{0};                                ///< The first frame of the file that the clip uses.
    u64 length{0};                                      ///< The frames of the clip. It must not be 0.
    f32 gain_db{0.0F};                                  ///< A gain of all the clip, in dB. 0 keeps the bits.
    u64 fade_in{0};                                     ///< The frames of the fade-in at the start.
    u64 fade_out{0};                                    ///< The frames of the fade-out at the end.
    dsp::FadeCurve curve{dsp::FadeCurve::equal_power};  ///< The curve of the fades.
    /// Compares all fields.
    friend bool operator==(const Clip&, const Clip&) = default;
};

/// One track of an area.
struct Track {
    u64 id{0};                 ///< A number that stays the same while the project is open.
    u64 start{0};              ///< The first frame, from the start of the area.
    u64 length{0};             ///< The frames of the track.
    std::vector<u64> indexes;  ///< The index points 2, 3 and so on, in frames from the start of the area.
    std::string isrc;          ///< The ISRC (12 characters, for example "USABC2600001"), or empty.
    Genre genre;               ///< The genre of the track.
    ChannelGroups groups;      ///< The channel groups that have audio.
    Texts texts;               ///< The text of the track in each channel.
    /// Compares all fields.
    friend bool operator==(const Track&, const Track&) = default;
};

/// One audio area of a disc.
struct Area {
    AreaKind kind{AreaKind::stereo};    ///< The kind of area.
    std::vector<Clip> clips;            ///< The clips that make the audio, in order.
    std::vector<Track> tracks;          ///< The tracks, in order.
    Texts texts;                        ///< The text of the area in each channel.
    bool disallow_digital_copy{false};  ///< True: "disallow digital copying"; false: comply with the list.
    /// Compares all fields.
    friend bool operator==(const Area&, const Area&) = default;
};

/// The kind of a disc.
enum class DiscType {
    hybrid,        ///< A high density layer and a CD layer.
    single_layer,  ///< One high density layer.
    dual_layer,    ///< Two high density layers.
};

/// One disc of the album.
struct Disc {
    u64 id{0};                         ///< A number that stays the same while the project is open.
    u16 number{1};                     ///< The number of the disc in the set, from 1.
    DiscType type{DiscType::hybrid};   ///< The kind of disc.
    std::string catalog;               ///< The catalog number of the disc (at most 16 characters), or empty.
    std::string image_name;            ///< The name of the disc image: 1 to 32 characters of 0-9, A-Z and _.
    u32 track_offset{0};               ///< The number of the tracks on the discs before this disc.
    Genre genre;                       ///< The genre of the disc.
    Date date;                         ///< The date of the disc.
    Texts texts;                       ///< The text of the disc in each channel.
    u8 cd_text_channel{0};             ///< The text channel for the CD text of the CD layer.
    std::optional<Area> stereo;        ///< The stereo area.
    std::optional<Area> multichannel;  ///< The multi-channel area.
    /// Compares all fields.
    friend bool operator==(const Disc&, const Disc&) = default;
};

/// An SACD album project.
struct Project {
    u16 set_size{1};                    ///< The number of discs in the set: 1 to 65535.
    std::string catalog;                ///< The catalog number of the album (at most 16 characters), or empty.
    Genre genre;                        ///< The genre of the album.
    Date date;                          ///< The date of the album.
    std::vector<TextChannel> channels;  ///< The text channels: at most 8.
    Texts texts;                        ///< The text of the album in each channel.
    std::vector<Disc> discs;            ///< The discs.
    u64 next_id{1};                     ///< The next free id.

    /// Gives a new id and moves next_id on.
    [[nodiscard]] u64 new_id() noexcept { return next_id++; }
    /// Compares all fields.
    friend bool operator==(const Project&, const Project&) = default;
};

/// Makes a project of one hybrid disc with a stereo area, one Latin text channel and the album title.
[[nodiscard]] Project new_project(std::string_view title);

/// Gives the frames of the audio of an area: the sum of its clip lengths.
[[nodiscard]] u64 area_length(const Area& area) noexcept;

/// Gives the first frame of a clip in the area, or no value for an unknown clip id.
[[nodiscard]] std::optional<u64> clip_start(const Area& area, u64 clip_id) noexcept;

/// Adds a clip at the end of an area and gives its id. With add_track true, a track that covers the clip follows the
/// tracks of the area.
u64 add_clip(Project& project, Area& area, std::string file, u64 source_start, u64 length, bool add_track = true);

/// Makes the tracks of an area again: one track for each clip, with no index points. Text and ISRCs of the old tracks
/// stay on the tracks with the same number.
void tracks_from_clips(Project& project, Area& area);

/// Gives the text of the first item of a type (not phonetic) in a channel, or an empty text.
[[nodiscard]] std::string text_of(const Texts& texts, usize channel, TextType type);

/// Sets the text of the first item of a type (not phonetic) in a channel. An empty text removes the item.
void set_text(Texts& texts, usize channel, TextType type, std::string text);

/// Gives the time code "mmm:ss:ff" of a number of frames, for example "003:20:15".
[[nodiscard]] std::string format_timecode(u64 frames);

/// Reads a time code: "mmm:ss:ff", "mm:ss:ff" or "ss:ff". It gives no value for bad text or seconds above 59 or
/// frames above 74.
[[nodiscard]] std::optional<u64> parse_timecode(std::string_view text) noexcept;

}  // namespace dc::sacd

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write the metadata tags of audio files: ID3v2 (MP3, WAV, AIFF), Vorbis comments (FLAC, Ogg,
/// Opus), MP4 atoms (M4A, ALAC), APE and ASF. TagLib does the work. The public headers do not include
/// TagLib headers.
///
/// These functions are not for the audio thread: they allocate and do file I/O.

#include <deckcast/base/result.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::tags {

/// The kind of an attached picture. The values are the ID3v2 APIC picture types.
enum class PictureType : std::uint8_t {
    other = 0,                  ///< Other.
    file_icon = 1,              ///< A 32x32 PNG file icon.
    other_file_icon = 2,        ///< Another file icon.
    front_cover = 3,            ///< The front cover. Most programs show this picture.
    back_cover = 4,             ///< The back cover.
    leaflet_page = 5,           ///< A page of the leaflet.
    media = 6,                  ///< The label side of the disc.
    lead_artist = 7,            ///< The lead artist or soloist.
    artist = 8,                 ///< The artist or performer.
    conductor = 9,              ///< The conductor.
    band = 10,                  ///< The band or orchestra.
    composer = 11,              ///< The composer.
    lyricist = 12,              ///< The lyricist or text writer.
    recording_location = 13,    ///< The recording location.
    during_recording = 14,      ///< A picture taken during the recording.
    during_performance = 15,    ///< A picture taken during the performance.
    movie_screen_capture = 16,  ///< A capture from a film or video.
    coloured_fish = 17,         ///< A bright coloured fish (an ID3v2 joke type).
    illustration = 18,          ///< An illustration.
    band_logo = 19,             ///< The logo of the band or artist.
    publisher_logo = 20,        ///< The logo of the publisher or label.
};

/// A picture that is attached to a file, for example the cover art.
struct Picture {
    PictureType type{PictureType::front_cover};  ///< The kind of picture.
    std::string mime_type;                       ///< For example "image/jpeg" or "image/png".
    std::string description;                     ///< A short text. Usually empty.
    std::vector<std::byte> data;                 ///< The bytes of the image file.

    /// Compares all the fields.
    friend bool operator==(const Picture&, const Picture&) = default;
};

/// The tags of one track, in the same form for all file formats.
///
/// An empty text or an empty optional means "no value". When the file has more than one value for a
/// text field (for example two artists), read_tags() joins them with "; ".
struct TrackTags {
    std::string title;           ///< The title of the track.
    std::string artist;          ///< The artist of the track.
    std::string album;           ///< The title of the album or release.
    std::string album_artist;    ///< The artist of the album.
    std::string genre;           ///< The genre.
    std::string composer;        ///< The composer.
    std::string comment;         ///< A comment.
    std::string grouping;        ///< The grouping (ID3v2 GRP1, MP4 ©grp).
    std::string work;            ///< The work or content group (ID3v2 TIT1).
    std::string label;           ///< The record label or publisher.
    std::string isrc;            ///< The International Standard Recording Code.
    std::string catalog_number;  ///< The catalogue number of the release.
    std::string barcode;         ///< The UPC or EAN barcode of the release.
    std::string key;             ///< The musical key as the file gives it, for example "8A" or "Am".
    std::string date;            ///< The release date: "YYYY", "YYYY-MM" or "YYYY-MM-DD".
    std::string lyrics;          ///< The lyrics, without time stamps.

    std::optional<int> track_number;  ///< The number of the track on its disc, from 1.
    std::optional<int> track_total;   ///< The number of tracks on the disc.
    std::optional<int> disc_number;   ///< The number of the disc, from 1.
    std::optional<int> disc_total;    ///< The number of discs.
    std::optional<double> bpm;        ///< The tempo in beats per minute.

    std::optional<double> replay_gain_track_gain;  ///< ReplayGain track gain in dB.
    std::optional<double> replay_gain_track_peak;  ///< ReplayGain track peak, linear (1.0 is full scale).
    std::optional<double> replay_gain_album_gain;  ///< ReplayGain album gain in dB.
    std::optional<double> replay_gain_album_peak;  ///< ReplayGain album peak, linear (1.0 is full scale).

    /// The other text tags of the file, as TagLib property names and values, for example
    /// {"MOOD", "Happy"}. A name that has more than one value occurs more than one time. Names are upper case.
    std::vector<std::pair<std::string, std::string>> extra;

    /// The attached pictures, in the order of the file.
    std::vector<Picture> pictures;

    /// Gives the year of the date, or no value when the date does not start with four digits.
    [[nodiscard]] std::optional<int> year() const noexcept;

    /// Gives the first picture of the given type, or nullptr.
    [[nodiscard]] const Picture* find_picture(PictureType type) const noexcept;

    /// Compares all the fields.
    friend bool operator==(const TrackTags&, const TrackTags&) = default;
};

/// The audio properties of a file, from its headers. For some formats they are estimates.
struct AudioProperties {
    std::int64_t length_ms{0};  ///< The length in milliseconds.
    int bitrate_kbps{0};        ///< The bit rate in kilobits per second.
    int sample_rate{0};         ///< The sample rate in Hz.
    int channels{0};            ///< The number of channels.
    int bits_per_sample{0};     ///< The sample size of lossless formats. 0 when the format has none.
};

/// The tags and the audio properties of one file.
struct FileTags {
    TrackTags tags;              ///< The tags.
    AudioProperties properties;  ///< The audio properties.
};

/// What write_tags() does with the data that TrackTags does not hold.
struct WriteOptions {
    /// When true, write_tags() removes the text tags of the file that are not in TrackTags::extra.
    /// When false (the default), they stay.
    bool remove_other_tags{false};

    /// When true (the default), the pictures of the file become TrackTags::pictures. When false, the
    /// pictures of the file stay as they are.
    bool write_pictures{true};
};

/// Gives the English name of a picture type, for example "Front Cover".
[[nodiscard]] const char* to_string(PictureType type) noexcept;

/// Tells if the file extension is a format that this library reads and writes. The test is on the
/// name only: it does not open the file.
[[nodiscard]] bool is_supported_extension(const std::filesystem::path& file);

/// Reads the tags of a file.
[[nodiscard]] Result<TrackTags> read_tags(const std::filesystem::path& file);

/// Reads the audio properties of a file.
[[nodiscard]] Result<AudioProperties> read_properties(const std::filesystem::path& file);

/// Reads the tags and the audio properties of a file. This opens the file one time.
[[nodiscard]] Result<FileTags> read_file(const std::filesystem::path& file);

/// Writes the tags to a file. Each field of TrackTags replaces the field in the file. An empty field
/// removes the field from the file. TagLib changes the file in place: make a copy first when the
/// original must stay.
[[nodiscard]] Result<void> write_tags(const std::filesystem::path& file, const TrackTags& tags,
                                      const WriteOptions& options = {});

}  // namespace dc::tags

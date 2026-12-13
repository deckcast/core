// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the tracks in one or more libraries that are the same as, or like, a song from a different
/// place, for example a guest drive. A remix is a different track from the original: the match tells
/// "same recording", "other edit of the same mix" and "different version" apart. Not for the audio
/// thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/library/library.hpp>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::library {

struct GuestFile;
struct GuestCatalog;

/// The kind of mix of a title, from the words in its brackets or after " - ".
enum class MixKind : u8 {
    original = 0,      ///< No mix words, or "Original Mix", "Album Version".
    remix = 1,         ///< A remix, rework, bootleg, VIP, flip, re-edit, mashup or dub by a different person.
    live = 2,          ///< A live recording.
    acoustic = 3,      ///< An acoustic or unplugged version.
    instrumental = 4,  ///< An instrumental.
    acapella = 5,      ///< An a cappella (vocals only).
    other = 6,         ///< Other words that name a version, for example "Demo".
};

/// The length or content edit of a mix. Two edits of one mix are the same song.
enum class EditKind : u8 {
    none = 0,      ///< No edit words.
    extended = 1,  ///< "Extended Mix", "Club Mix", "12" Mix", "Long Version".
    radio = 2,     ///< "Radio Edit", "Single Version", "Short Edit".
    clean = 3,     ///< "Clean", "Dirty", "Explicit".
    remaster = 4,  ///< "Remastered", "2023 Remaster".
};

/// The parts of a track title.
struct TitleParts {
    std::string base;                   ///< The title without mix words and featured artists, normalized.
    MixKind mix{MixKind::original};     ///< The kind of mix.
    std::string remixer;                ///< For a remix: the normalized name before the mix word, or empty.
    std::string other;                  ///< For MixKind::other: the normalized version words.
    EditKind edit{EditKind::none};      ///< The edit.
    std::vector<std::string> featured;  ///< The normalized featured artists ("feat.", "ft.", "featuring").

    /// Compares all the fields.
    friend bool operator==(const TitleParts&, const TitleParts&) = default;
};

/// Gives text for a compare: ASCII letters in lower case, "&" as "and", other punctuation as space, and
/// one space between words. Bytes of UTF-8 characters stay as they are.
[[nodiscard]] std::string normalize_text(std::string_view text);

/// Splits a title into its base, its mix, its edit and its featured artists. For example
/// "Song (feat. B) [Someone Remix] (Radio Edit)" gives base "song", mix remix, remixer "someone",
/// edit radio and featured {"b"}. Brackets that hold no mix words stay in the base.
[[nodiscard]] TitleParts parse_title(std::string_view title);

/// Splits an artist text into normalized names at ",", "&", ";", "/", " x ", " vs ", "feat.", "ft." and
/// "featuring". The names are sorted and unique.
[[nodiscard]] std::vector<std::string> split_artists(std::string_view artist);

/// How a library track compares with a song, from the best to the weakest.
enum class MatchKind : u8 {
    same_file = 0,          ///< The files have the same size and the same SHA-256.
    same_recording = 1,     ///< Same ISRC, or same title, artist, mix and edit, and about the same length.
    other_edit = 2,         ///< Same title, artist and mix, but a different edit or length.
    different_version = 3,  ///< Same title and artist, but a different mix: a remix and the original, or two remixes.
    similar = 4,            ///< A similar title, and the same artist or no artist.
};

/// Gives the English name of a match kind, for logs and the UI: "same file", "same recording" and so on.
[[nodiscard]] const char* to_string(MatchKind kind) noexcept;

/// The facts of a song to match.
struct MatchSource {
    std::string title;             ///< The title.
    std::string artist;            ///< The artist.
    std::string isrc;              ///< The ISRC, or empty.
    s64 length_ms{0};              ///< The length, or 0 when it is not known.
    s64 size{0};                   ///< The file size, or 0.
    std::filesystem::path path;    ///< The file, for the hash compare, or empty.
    std::vector<u32> fingerprint;  ///< The acoustic fingerprint items, or empty (dc::analysis::fingerprint_file).
};

/// Gives the match source of a guest file.
[[nodiscard]] MatchSource match_source(const GuestFile& file);

/// The settings of the match.
struct MatchOptions {
    bool compare_hashes{true};      ///< Read the files of the same size to find the same file.
    int max_candidates{100};        ///< The most tracks to read from one library for one song.
    s64 length_tolerance_ms{3000};  ///< The largest length difference of one recording.
    f64 min_similarity{0.6};        ///< The smallest word overlap of the titles for MatchKind::similar.
    f64 fingerprint_same{0.7};      ///< The smallest audio coverage of one recording (FingerprintMatch::coverage).
    f64 fingerprint_shared{0.3};    ///< The smallest audio coverage of two edits of one recording.
};

/// One library track that matches a song.
struct LibraryMatch {
    usize library{0};                    ///< The index of the library in the span that was given.
    TrackId track{0};                    ///< The track.
    MatchKind kind{MatchKind::similar};  ///< How the track compares.
    f64 score{0.0};                      ///< From 0 to 1. A higher score is a better match.
    std::string title;                   ///< The title of the track, for the UI.
    std::string artist;                  ///< The artist of the track, for the UI.
    std::optional<f64> audio_coverage;   ///< The coverage of the fingerprint compare, when both had one.
};

/// The result of a compare of two fingerprints at their best alignment.
struct FingerprintMatch {
    f64 coverage{0.0};    ///< The part of the shorter fingerprint whose items agree (6 bit errors or fewer).
    f64 similarity{0.0};  ///< 1 minus the bit error rate of the overlap.
    s32 offset{0};        ///< The best alignment: item i of a is item i + offset of b.
};

/// Gives the lookup keys of fingerprint items: the high 20 bits of every stride-th item, sorted and
/// unique. The library keeps the keys of each track with a stride of 6. A query uses a stride of 1, so
/// it finds a track at any alignment.
[[nodiscard]] std::vector<u32> fingerprint_keys(std::span<const u32> items, usize stride = 6);

/// Compares two fingerprints at each alignment from -max_offset to max_offset items, and gives the best.
/// A max_offset below 0 tries all alignments. Two copies of one recording in different formats give a
/// coverage near 1. Different recordings, also a remix and its original, give a coverage near 0.
[[nodiscard]] FingerprintMatch compare_fingerprints(std::span<const u32> a, std::span<const u32> b,
                                                    s32 max_offset = -1);

/// Compares a song with a track by the tags and the length only (no hash and no fingerprint). Gives no value when the
/// track does not match.
[[nodiscard]] std::optional<MatchKind> compare_track(const MatchSource& source, const Track& track,
                                                     const MatchOptions& options = {});

/// Finds the tracks in each library that match a song. The candidates are the tracks with the same
/// ISRC, the same file size, the tracks that share fingerprint keys, and the tracks that a search for the
/// base title finds. When the song and a track both have a fingerprint, the sound decides: the same
/// sound is the same recording (or another edit when the lengths are different) also when the tags are
/// wrong, and a different sound is never the same recording. The result is sorted from the best match.
[[nodiscard]] Result<std::vector<LibraryMatch>> find_library_matches(std::span<Library* const> libraries,
                                                                     const MatchSource& source,
                                                                     const MatchOptions& options = {});

/// Finds the matches of each file of a guest catalog, in the order of the catalog.
[[nodiscard]] Result<std::vector<std::vector<LibraryMatch>>> match_guest_catalog(std::span<Library* const> libraries,
                                                                                 const GuestCatalog& catalog,
                                                                                 const MatchOptions& options = {});

/// Tells if the matches have the song already: a match of kind same_file or same_recording. A remix
/// or another edit is not the song.
[[nodiscard]] bool already_have(std::span<const LibraryMatch> matches) noexcept;

}  // namespace dc::library

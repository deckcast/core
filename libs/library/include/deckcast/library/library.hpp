// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The music library: tracks, playlists, crates, play history and search, in a dc_db database.
///
/// A Library is for one thread at a time, as its connection is. It is not for the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::library {

/// The ID of a track in the library. IDs start at 1.
using TrackId = s64;

/// The ID of one play in the play log.
using PlayId = s64;

/// The names of the DeckCast programs that record plays. Each program has its own play history and
/// its own play statistics: a play in one program does not change the statistics of a different
/// program. A different name is also valid: see is_valid_app().
namespace apps {
inline constexpr std::string_view air = "air";      ///< DeckCast Air, broadcast playout.
inline constexpr std::string_view floor = "floor";  ///< DeckCast Floor, DJ performance.
inline constexpr std::string_view vox = "vox";      ///< DeckCast Vox, karaoke.
inline constexpr std::string_view roll = "roll";    ///< DeckCast Roll.
inline constexpr std::string_view dub = "dub";      ///< DeckCast Dub, disc tools.
inline constexpr std::string_view label = "label";  ///< DeckCast Label, the tag editor.
inline constexpr std::string_view keep = "keep";    ///< DeckCast Keep, the media server.
/// The name of the plays of an older library, from before plays had a program.
inline constexpr std::string_view legacy = "legacy";
}  // namespace apps

/// Tells if a program name is valid: 1 to 100 characters of a to z, 0 to 9, ".", "_" and "-".
/// These are the rules of the module names of dc_db.
[[nodiscard]] bool is_valid_app(std::string_view app) noexcept;

/// The ID of a playlist or a playlist folder.
using PlaylistId = s64;

/// The ID of a crate.
using CrateId = s64;

/// The schema version that this library code writes.
inline constexpr int schema_version = 5;

/// The name of the schema module of the library in a shared database, and the module of its
/// changes in the change log.
inline constexpr std::string_view module = "library";

/// One track: a file, its tags and the data that the library adds.
struct Track {
    TrackId id{0};               ///< 0 until the library stores the track.
    std::filesystem::path path;  ///< The audio file. Unique in the library.
    s64 file_size{0};            ///< The size of the file in bytes, when it was read.
    s64 file_mtime{0};           ///< The modification time of the file, in seconds since 1970.

    std::string title;                     ///< The title.
    std::string artist;                    ///< The artist.
    std::string album;                     ///< The album or release.
    std::string album_artist;              ///< The artist of the album.
    std::string genre;                     ///< The genre.
    std::string composer;                  ///< The composer.
    std::string comment;                   ///< A comment.
    std::string grouping;                  ///< The grouping.
    std::string label;                     ///< The record label.
    std::string isrc;                      ///< The ISRC.
    std::string catalog_number;            ///< The catalogue number of the release.
    std::string barcode;                   ///< The barcode of the release.
    std::string key;                       ///< The musical key as text, for example "8A" or "Am".
    std::string date;                      ///< The release date: "YYYY", "YYYY-MM" or "YYYY-MM-DD".
    std::optional<int> track_number;       ///< The number of the track on its disc.
    std::optional<int> track_total;        ///< The number of tracks on the disc.
    std::optional<int> disc_number;        ///< The number of the disc.
    std::optional<int> disc_total;         ///< The number of discs.
    std::optional<f64> bpm;                ///< The tempo in beats per minute.
    std::optional<f64> replay_gain_track;  ///< ReplayGain track gain in dB.
    std::optional<f64> replay_gain_album;  ///< ReplayGain album gain in dB.

    s64 length_ms{0};        ///< The length in milliseconds.
    int bitrate_kbps{0};     ///< The bit rate in kilobits per second.
    int sample_rate{0};      ///< The sample rate in Hz.
    int channels{0};         ///< The number of channels.
    int bits_per_sample{0};  ///< The sample size of lossless formats, or 0.

    int rating{0};             ///< The rating from 0 (none) to 5 stars.
    std::optional<u32> color;  ///< A colour label as 0xRRGGBB.
    s64 date_added_ms{0};      ///< When the track was added, in milliseconds since 1970.

    /// Compares all the fields.
    friend bool operator==(const Track&, const Track&) = default;
};

/// The result of scan_file().
struct ScanResult {
    TrackId id{0};        ///< The track of the file.
    bool added{false};    ///< True when the file was not in the library before.
    bool updated{false};  ///< True when the library read the tags again, because the file changed.
};

/// A playlist or a playlist folder.
struct Playlist {
    PlaylistId id{0};                  ///< The ID.
    std::string name;                  ///< The name.
    std::optional<PlaylistId> parent;  ///< The folder that holds it, or no value at the top level.
    bool is_folder{false};             ///< True for a folder, which holds playlists and no tracks.
    int position{0};                   ///< The order in its folder, from 0.

    /// Compares all the fields.
    friend bool operator==(const Playlist&, const Playlist&) = default;
};

/// A crate: a set of tracks with no order. Crates can hold other crates.
struct Crate {
    CrateId id{0};                  ///< The ID.
    std::string name;               ///< The name.
    std::optional<CrateId> parent;  ///< The crate that holds it, or no value at the top level.

    /// Compares all the fields.
    friend bool operator==(const Crate&, const Crate&) = default;
};

/// The kind of a cue point.
enum class CueKind : u8 {
    memory = 0,    ///< A memory cue: a stored position in the list of the track.
    hot = 1,       ///< A hot cue: a position on a pad. slot is the pad, from 0.
    loop = 2,      ///< A stored loop from start_ms to end_ms. slot is the pad, or -1.
    fade_in = 3,   ///< The start of the fade-in of an automatic mix.
    fade_out = 4,  ///< The start of the fade-out of an automatic mix.
    load = 5,      ///< The position where a deck starts when it loads the track.
};

/// A cue point or a stored loop of a track.
struct Cue {
    CueKind kind{CueKind::memory};  ///< The kind.
    int slot{-1};                   ///< The pad of a hot cue or loop, from 0, or -1.
    f64 start_ms{0.0};              ///< The position, in milliseconds from the start of the file.
    std::optional<f64> end_ms;      ///< The end of a loop, or no value.
    std::string name;               ///< The name, or empty.
    std::optional<u32> color;       ///< The colour as 0xRRGGBB, or no value.

    /// Compares all the fields.
    friend bool operator==(const Cue&, const Cue&) = default;
};

/// A point of the beat grid: the position of a beat and the tempo from that beat to the next
/// marker. A track with a constant tempo has one marker.
struct BeatMarker {
    f64 position_ms{0.0};  ///< The position of the beat, in milliseconds from the start of the file.
    f64 bpm{0.0};          ///< The tempo from this beat on.
    int beat_in_bar{1};    ///< The number of the beat in its bar, from 1 to 4.

    /// Compares all the fields.
    friend bool operator==(const BeatMarker&, const BeatMarker&) = default;
};

/// The acoustic fingerprint of a track, as dc::analysis::fingerprint_file() makes it.
struct TrackFingerprint {
    s32 algorithm{0};        ///< The Chromaprint algorithm.
    u32 item_ms{0};          ///< The time of one item, in milliseconds.
    s64 duration_ms{0};      ///< The length of the audio that was fingerprinted.
    std::vector<u32> items;  ///< The items.

    /// Compares all the fields.
    friend bool operator==(const TrackFingerprint&, const TrackFingerprint&) = default;
};

/// A track that shares fingerprint keys with a query, and the number of keys that it shares.
struct FingerprintCandidate {
    TrackId track{0};  ///< The track.
    s64 hits{0};       ///< The number of shared keys.
};

/// One play to record with record_play().
///
/// When track has a value and title is empty, record_play() copies the title, artist and album of
/// the track. Thus the history shows what played, also after the tags change or the track is
/// removed. An item that is not in the library (for example a jingle or an advert) has no track and
/// gives its own title.
struct PlayRecord {
    std::string app;               ///< The program that played it, for example apps::air.
    std::optional<TrackId> track;  ///< The track, or no value for an item that is not in the library.
    s64 played_at_ms{0};           ///< When the play started, in milliseconds since 1970.
    std::string source;            ///< The deck or the input in the program, for example "deck1". Can be empty.
    std::string title;             ///< The title at the time of the play.
    std::string artist;            ///< The artist at the time of the play.
    std::string album;             ///< The album at the time of the play.
};

/// One play in the play log of a program.
struct HistoryEntry {
    PlayId id{0};                  ///< The ID of the play. A program can key its own data to it.
    std::string app;               ///< The program that played it.
    std::optional<TrackId> track;  ///< The track, or no value when the item is not in the library (any more).
    s64 played_at_ms{0};           ///< When the play started, in milliseconds since 1970.
    std::string source;            ///< The deck or the input in the program.
    std::string title;             ///< The title at the time of the play.
    std::string artist;            ///< The artist at the time of the play.
    std::string album;             ///< The album at the time of the play.

    /// Compares all the fields.
    friend bool operator==(const HistoryEntry&, const HistoryEntry&) = default;
};

/// The settings of history().
struct HistoryQuery {
    std::string app;               ///< The program. history() gives the plays of this program only.
    std::optional<s64> since_ms;   ///< When it has a value: only the plays at or after this time.
    std::optional<TrackId> track;  ///< When it has a value: only the plays of this track.
    int limit{100};                ///< The maximum number of plays.
};

/// The play statistics of one track in one program.
struct PlayStats {
    s64 play_count{0};                  ///< How many times the program played the track.
    std::optional<s64> last_played_ms;  ///< The last play in the program, in milliseconds since 1970.

    /// Compares all the fields.
    friend bool operator==(const PlayStats&, const PlayStats&) = default;
};

/// The settings of search().
struct SearchOptions {
    int limit{200};  ///< The maximum number of results.
};

/// The music library in one database.
class Library {
public:
    /// Opens or makes the library database, and changes its schema to the current version.
    /// Gives ErrorCode::unsupported for a back end that has no library schema yet, or for a database
    /// that a newer program made.
    ///
    /// The library records each change in the change log of the database (see
    /// deckcast/db/changes.hpp), with the origin, for example "ripper". Thus the other programs that
    /// use the same database see the change.
    [[nodiscard]] static Result<std::unique_ptr<Library>> open(const db::Config& config, std::string_view origin = {});

    /// Uses a connection that is already open, for example from db::open_profile().
    [[nodiscard]] static Result<std::unique_ptr<Library>> open(std::unique_ptr<db::Connection> connection,
                                                               std::string_view origin = {});

    /// Closes the database.
    ~Library();

    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    /// Gives the database connection, for example for a transaction around many changes.
    [[nodiscard]] db::Connection& connection() noexcept { return *db_; }

    // Tracks

    /// Adds a track. Gives ErrorCode::conflict when the path is already in the library.
    /// When date_added_ms is 0, the library sets it to now. Gives the new ID.
    [[nodiscard]] Result<TrackId> add_track(const Track& track);

    /// Writes all the fields of a track that is in the library. The play statistics do not change:
    /// use record_play() for plays.
    [[nodiscard]] Result<void> update_track(const Track& track);

    /// Removes a track. Its playlist entries, crate entries and play statistics go too. Its plays stay
    /// in the play log with their snapshot, and with no track.
    [[nodiscard]] Result<void> remove_track(TrackId id);

    /// Gives the track, or no value when the ID is not in the library.
    [[nodiscard]] Result<std::optional<Track>> find_track(TrackId id);

    /// Gives the track of a file, or no value when the file is not in the library.
    [[nodiscard]] Result<std::optional<Track>> find_track_by_path(const std::filesystem::path& path);

    /// Gives the number of tracks.
    [[nodiscard]] Result<s64> track_count();

    /// Gives the IDs of all tracks, in the order of the IDs. For export.
    [[nodiscard]] Result<std::vector<TrackId>> track_ids();

    /// Adds a file to the library, or reads its tags again when its size or time changed.
    /// The library data (rating, colour, date added) and the play statistics stay.
    [[nodiscard]] Result<ScanResult> scan_file(const std::filesystem::path& path);

    // History

    /// Records a play of one program: adds an entry to the play log of the program. When the play
    /// has a track, it also adds 1 to the play count of the track in that program and sets its last
    /// play. The statistics of the other programs do not change. Gives the ID of the play.
    ///
    /// Gives ErrorCode::invalid_argument for a program name that is not valid, and
    /// ErrorCode::not_found for a track that is not in the library.
    [[nodiscard]] Result<PlayId> record_play(const PlayRecord& play);

    /// Gives the plays of one program from the newest to the oldest, at most query.limit entries.
    /// The plays of the other programs are not in the result.
    [[nodiscard]] Result<std::vector<HistoryEntry>> history(const HistoryQuery& query);

    /// Gives the play statistics of a track in one program. A track that the program did not play
    /// gives a play count of 0 and no last play.
    [[nodiscard]] Result<PlayStats> play_stats(std::string_view app, TrackId id);

    /// Sets the play statistics of a track in one program, for example from an import. The play log
    /// does not change. Gives ErrorCode::not_found for a track that is not in the library.
    [[nodiscard]] Result<void> set_play_stats(std::string_view app, TrackId id, const PlayStats& stats);

    /// Gives the tracks that one program played the most, from the highest play count down, at most
    /// limit tracks. Equal counts are ordered by the newest last play first, then by the highest track ID.
    [[nodiscard]] Result<std::vector<std::pair<TrackId, PlayStats>>> most_played(std::string_view app, int limit = 100);

    // Playlists

    /// Makes a playlist, or a folder when is_folder is true, at the end of its folder.
    [[nodiscard]] Result<PlaylistId> create_playlist(std::string_view name, std::optional<PlaylistId> parent = {},
                                                     bool is_folder = false);

    /// Changes the name of a playlist or folder.
    [[nodiscard]] Result<void> rename_playlist(PlaylistId id, std::string_view name);

    /// Removes a playlist, or a folder and all that it holds.
    [[nodiscard]] Result<void> remove_playlist(PlaylistId id);

    /// Gives all playlists and folders, ordered by folder and position.
    [[nodiscard]] Result<std::vector<Playlist>> playlists();

    /// Gives the tracks of a playlist in order. A track can occur more than one time.
    [[nodiscard]] Result<std::vector<TrackId>> playlist_tracks(PlaylistId id);

    /// Inserts tracks into a playlist before the entry at index, or at the end when index has no value.
    [[nodiscard]] Result<void> insert_into_playlist(PlaylistId id, std::span<const TrackId> tracks,
                                                    std::optional<int> index = {});

    /// Removes the entry at the index from a playlist.
    [[nodiscard]] Result<void> remove_from_playlist(PlaylistId id, int index);

    /// Moves the entry at index "from" so that it is at index "to".
    [[nodiscard]] Result<void> move_in_playlist(PlaylistId id, int from, int to);

    // Crates

    /// Makes a crate.
    [[nodiscard]] Result<CrateId> create_crate(std::string_view name, std::optional<CrateId> parent = {});

    /// Changes the name of a crate.
    [[nodiscard]] Result<void> rename_crate(CrateId id, std::string_view name);

    /// Removes a crate and the crates that it holds. The tracks stay in the library.
    [[nodiscard]] Result<void> remove_crate(CrateId id);

    /// Gives all crates, ordered by name.
    [[nodiscard]] Result<std::vector<Crate>> crates();

    /// Gives the tracks of a crate, ordered by ID.
    [[nodiscard]] Result<std::vector<TrackId>> crate_tracks(CrateId id);

    /// Adds tracks to a crate. A track that is already in the crate is not added again.
    [[nodiscard]] Result<void> add_to_crate(CrateId id, std::span<const TrackId> tracks);

    /// Removes tracks from a crate.
    [[nodiscard]] Result<void> remove_from_crate(CrateId id, std::span<const TrackId> tracks);

    // Cue points and beat grids

    /// Gives the cue points and loops of a track, in the order of their positions.
    [[nodiscard]] Result<std::vector<Cue>> cues(TrackId id);

    /// Replaces all the cue points and loops of a track. A missing track gives ErrorCode::not_found.
    [[nodiscard]] Result<void> set_cues(TrackId id, std::span<const Cue> cues);

    /// Gives the beat grid of a track, in the order of the positions. Empty when the track has none.
    [[nodiscard]] Result<std::vector<BeatMarker>> beat_grid(TrackId id);

    /// Replaces the beat grid of a track. A missing track gives ErrorCode::not_found.
    [[nodiscard]] Result<void> set_beat_grid(TrackId id, std::span<const BeatMarker> markers);

    // Fingerprints

    /// Replaces the fingerprint of a track and its lookup keys (fingerprint_keys() of
    /// deckcast/library/track_match.hpp). A missing track gives ErrorCode::not_found.
    [[nodiscard]] Result<void> set_fingerprint(TrackId id, const TrackFingerprint& fingerprint);

    /// Gives the fingerprint of a track, or no value when it has none.
    [[nodiscard]] Result<std::optional<TrackFingerprint>> fingerprint(TrackId id);

    /// Removes the fingerprint of a track. A track with no fingerprint is not an error.
    [[nodiscard]] Result<void> remove_fingerprint(TrackId id);

    /// Gives up to limit tracks that have no fingerprint, by ID, for a background job.
    [[nodiscard]] Result<std::vector<TrackId>> tracks_without_fingerprint(int limit = 100);

    /// Gives the tracks that share fingerprint keys with a query, the most shared keys first.
    [[nodiscard]] Result<std::vector<FingerprintCandidate>> fingerprint_candidates(std::span<const u32> keys,
                                                                                   int limit = 20);

    // Search

    /// Finds tracks whose text fields contain all the words of the text, best matches first.
    /// Each word matches the start of a word in title, artist, album, album artist, genre, composer,
    /// label, comment, grouping or key. Case and accents are ignored.
    [[nodiscard]] Result<std::vector<TrackId>> search(std::string_view text, const SearchOptions& options = {});

private:
    /// Takes the open connection and its change log. Use open().
    Library(std::unique_ptr<db::Connection> db, std::unique_ptr<db::ChangeLog> changes);

    /// Records a change of a row of the library in the change log.
    [[nodiscard]] Result<void> changed(std::string_view entity, s64 id, db::ChangeType type);

    /// Runs a statement that must change one row, and records the change, in one transaction.
    [[nodiscard]] Result<void> logged_one(std::string_view sql, std::initializer_list<db::Value> values,
                                          const char* not_found, std::string_view entity, s64 id, db::ChangeType type);

    /// Removes a playlist or crate with the rows below it, and records the change, in one transaction.
    [[nodiscard]] Result<void> logged_tree(std::string_view table, s64 id, const char* not_found);

    /// The prepared statements that the library keeps for the frequent operations.
    struct Statements;

    /// Runs a kept SELECT of one track with one parameter.
    [[nodiscard]] Result<std::optional<Track>> find_one(std::unique_ptr<db::Statement>& slot, std::string_view sql,
                                                        const db::Value& value);

    std::unique_ptr<db::Connection> db_;
    std::unique_ptr<db::ChangeLog> changes_;  // After db_, so that it is destroyed first.
    std::unique_ptr<Statements> statements_;  // After db_, so that it is destroyed first.
};

}  // namespace dc::library

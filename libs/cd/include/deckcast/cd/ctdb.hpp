// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The CUETools database (CTDB): the lookup of a disc, and the check of a rip against the track
/// checksums of the database, with a search for a different offset of the pressing.
///
/// The track checksum of CTDB is the CRC-32 (the zlib form) of the audio bytes of a track. The
/// first 5880 samples (10 sectors) of the first track are not in its checksum. The last 5880 + r
/// samples of the last track are not in its checksum, where r is the audio length in samples modulo
/// 5880. A pressing with a different offset gives the same audio, shifted by a number of samples;
/// the check tries each shift from -5880 to 5880 samples.
///
/// The repair data of CTDB is a Reed-Solomon code over GF(2^16). The audio after the first 5880
/// samples is cut into rows of 11760 16-bit words (5880 samples). Each of the 11760 columns is one
/// code with up to 16 syndromes, so the repair can correct up to 8 wrong words in each column. See
/// docs/modules/cd.md for the format.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/toc.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::cd {

/// The samples of the window of the CTDB checksums (10 sectors), and the largest shift of the search.
inline constexpr std::int32_t ctdb_window_samples = 5880;

/// The 16-bit words of one row of the CTDB repair data (the number of columns).
inline constexpr std::int32_t ctdb_stride_words = 2 * ctdb_window_samples;

/// The largest number of syndromes of a column of the repair data.
inline constexpr int ctdb_max_parity = 16;

/// One entry of the database: the checksums of one pressing of the disc.
struct CtdbEntry {
    std::int64_t id{0};                     ///< The number of the entry.
    std::uint32_t crc32{0};                 ///< The checksum of the whole disc.
    int confidence{0};                      ///< The number of rips that gave this entry.
    std::string toc;                        ///< The TOC of the entry, as CTDB writes it.
    std::vector<std::uint32_t> track_crcs;  ///< The checksum of each audio track, or empty.
    bool has_parity{false};                 ///< True when the database has repair data for the entry.
    std::string parity_url;                 ///< The address of the repair data, or empty.
    int npar{0};                            ///< The number of syndromes of each column in the repair data.
    std::int32_t stride{0};                 ///< The row of the repair data in samples (5880), or 0.
    std::vector<std::uint16_t> syndrome;    ///< The syndromes of the first column, or empty.
};

/// The answer of the database for a disc.
struct CtdbData {
    bool found{false};               ///< True when the database has the disc.
    std::vector<CtdbEntry> entries;  ///< The entries, one for each pressing.
};

/// Gives the TOC of a disc as CTDB writes it: the start sector (LBA) of each track, with "-" before
/// a data track, then the lead-out, with ":" between the values. For example "0:15213:32164:46442".
[[nodiscard]] std::string ctdb_toc(const Toc& toc);

/// Gives the lookup URL of a disc. Send a GET request: HTTP 404 means that the database does not
/// have the disc, and HTTP 200 gives the XML answer for parse_ctdb_response().
[[nodiscard]] std::string ctdb_lookup_url(const Toc& toc);

/// Reads the XML answer of a lookup. Entries with no toc are left out. It fails with parse for
/// text that is not a CTDB answer.
[[nodiscard]] Result<CtdbData> parse_ctdb_response(std::string_view xml);

/// Gives the size in bytes of the first `npar` syndrome rows of the repair data (`npar` from 1 to 16).
/// The rows come in order, so a GET request with the header "Range: bytes=0-(size - 1)" to
/// CtdbEntry::parity_url gives the data for CtdbAccumulator::repair(). Start with 4 rows, and get more
/// rows when the repair needs them.
[[nodiscard]] std::int64_t ctdb_parity_bytes(int npar) noexcept;

/// Gives the submission URL of CTDB. Send a POST request with the body of ctdb_submit_body().
[[nodiscard]] std::string ctdb_submit_url();

/// The result of the check of a rip against one entry with the repair data.
struct CtdbCheck {
    bool found{false};           ///< True when the entry matches the rip at a shift, with or without errors.
    std::int32_t shift{0};       ///< The shift in samples of the match (as CtdbTrackMatch::shift).
    bool has_errors{true};       ///< False when the rip is the same as the entry at the shift.
    int first_column_errors{0};  ///< The wrong words in the first column at the shift.
};

/// One change of a repair: add (XOR) a 16-bit value to one word of the rip.
struct CtdbFix {
    std::int64_t byte{0};    ///< The byte of the word, from the start of the first audio track.
    std::uint16_t value{0};  ///< The value to add to the word (little-endian).
};

/// The changes that repair a rip.
struct CtdbRepair {
    bool can_recover{false};     ///< True when the repair data can correct all errors.
    int npar{0};                 ///< The number of syndromes of each column that were used.
    std::int32_t shift{0};       ///< The shift of the repair.
    std::vector<CtdbFix> fixes;  ///< The changes, in order of the byte. Empty when can_recover is false.
    bool crc_ok{false};          ///< True when the repaired rip has the checksum of the entry.

    /// Gives the sectors (from the start of the first audio track) that the fixes change, in order.
    [[nodiscard]] std::vector<std::int32_t> sectors() const;

    /// Applies the fixes to a part of the rip: `audio` starts at byte `first_byte` of the rip.
    void apply(std::span<std::uint8_t> audio, std::int64_t first_byte) const;
};

/// The values of a submission that are not from the audio.
struct CtdbSubmitInfo {
    int confidence{1};           ///< How many times the rip was found accurate (CUETools sends 1 for a confirmation).
    int quality{100};            ///< The quality of the rip, from 0 to 100.
    std::string user_id;         ///< An identifier of the installation. Do not use personal data.
    std::string drive_name;      ///< The name of the drive, or empty.
    std::string barcode;         ///< The barcode of the disc, or empty.
    std::string artist;          ///< The artist, or empty.
    std::string title;           ///< The title, or empty.
    std::int64_t confirm_id{0};  ///< The entry that the rip confirms, or 0 for a new entry.
    std::int32_t shift{0};       ///< The shift of the confirmed entry (CtdbCheck::shift).
    int npar{ctdb_max_parity};   ///< The syndromes of each column to send (from 1 to 16).
    bool parity_file{false};     ///< True to send the repair data. Send it when CTDB asks for it.
};

/// The fields of a submission.
struct CtdbSubmission {
    std::vector<std::pair<std::string, std::string>> fields;  ///< The form fields, in order.
    std::vector<std::uint8_t> parity_file;                    ///< The repair data, or empty.
};

/// Gives a submission with fewer syndromes from a submission with all 16 rows of repair data
/// (CtdbSubmitInfo::npar 16 and parity_file true). Make the full submission once, keep it, and use
/// this function for the first send (parity_file false) and for the send that CTDB asks for (its
/// CtdbSubmitResult::npar). The function changes the fields npar, syndrome and parityfile, and keeps
/// the first `npar` rows of the repair data when `parity_file` is true. It fails with
/// invalid_argument when `npar` is not from 1 to the rows of `full`, or `full` has no repair data.
[[nodiscard]] Result<CtdbSubmission> ctdb_reduce_submission(const CtdbSubmission& full, int npar, bool parity_file);

/// Gives the body of the POST request of a submission, as multipart/form-data with a boundary. The
/// boundary must not be in the data: use a random text of 20 or more characters. The Content-Type
/// header is "multipart/form-data; boundary=" and the boundary.
[[nodiscard]] std::vector<std::uint8_t> ctdb_submit_body(const CtdbSubmission& submission, std::string_view boundary);

/// The answer of CTDB to a submission.
struct CtdbSubmitResult {
    std::string status;   ///< For example "success" or "parity needed".
    std::string message;  ///< The text of the answer.
    int npar{0};          ///< The syndromes that CTDB asks for, when it asks for the repair data.

    /// Tells if CTDB asks for the repair data. Then send the submission again with parity_file true.
    [[nodiscard]] bool parity_needed() const noexcept { return status == "parity needed"; }
};

/// Reads the XML answer of a submission. It fails with parse for text that is not a CTDB answer.
[[nodiscard]] Result<CtdbSubmitResult> parse_ctdb_submit_response(std::string_view xml);

/// The result of the check of one track.
struct CtdbTrackMatch {
    int number{0};          ///< The track number.
    bool checked{false};    ///< False when the track is too short for the check (under 20 sectors).
    std::uint32_t crc{0};   ///< The checksum of the rip, with no shift.
    int confidence{0};      ///< The confidence of the entries that match the track, at the best shift. 0: no match.
    std::int32_t shift{0};  ///< The shift in samples of the match. 0 when the pressing has the same offset.
    int total{0};           ///< The confidence of all entries that have track checksums.

    /// Tells if an entry of the database matches the track.
    [[nodiscard]] bool accurate() const noexcept { return confidence > 0; }
};

/// Calculates the CTDB checksums of the audio of a disc while it is ripped, and checks them against
/// the database. Give it the audio of all audio tracks of the first session in order: the TOC range
/// of each track, from the first audio track to the end of the audio. It keeps only the checksums
/// and 11760 samples at the edges of each track, so its memory does not depend on the disc length.
///
/// With `syndromes` true, it also calculates the syndromes of the repair data (about 0.5 MB of memory,
/// and more time). They are necessary for check(), repair() and submission().
class CtdbAccumulator {
public:
    /// Makes the accumulator for the audio tracks of a TOC.
    explicit CtdbAccumulator(const Toc& toc, bool syndromes = false);

    /// Adds the next bytes of the audio (16-bit stereo, little-endian). Bytes after the end are ignored.
    void add(std::span<const std::uint8_t> audio);

    /// Tells if all audio of the disc was added.
    [[nodiscard]] bool complete() const noexcept { return position_ >= total_bytes_; }

    /// Gives the checksum of each audio track at a shift in samples, from -5880 to 5880. A track that
    /// is too short gives 0. Call it only when complete() is true.
    [[nodiscard]] std::vector<std::uint32_t> track_crcs(std::int32_t shift = 0) const;

    /// Checks each audio track against the entries. A track matches when its checksum at a shift is
    /// in an entry; shift 0 comes first, then the shift with the most confidence. Call it only when
    /// complete() is true.
    [[nodiscard]] std::vector<CtdbTrackMatch> match(const CtdbData& data) const;

    /// Gives the checksum of the whole disc (CtdbEntry::crc32) at a shift in samples, from -5880 to
    /// 5880. Call it only when complete() is true.
    [[nodiscard]] std::uint32_t disc_crc(std::int32_t shift = 0) const;

    /// Tells if the accumulator calculates the syndromes, and if the disc is long enough for them.
    [[nodiscard]] bool has_syndromes() const noexcept { return !remainders_.empty(); }

    /// Gives the first `npar` syndromes of the first `columns` columns at a shift in samples (from
    /// -5879 to 5879), as CTDB writes them: row by row, 16-bit little-endian. It is empty when
    /// has_syndromes() is false. Call it only when complete() is true.
    [[nodiscard]] std::vector<std::uint8_t> syndrome_bytes(int npar, std::int32_t columns,
                                                           std::int32_t shift = 0) const;

    /// Finds the shift at which an entry matches the rip with the syndromes of the entry: first the
    /// shift with no errors in the first column, then with 1 error, and so on. It fails with
    /// invalid_argument when has_syndromes() is false, and with unsupported for an entry with no
    /// syndromes, a different row size or a different TOC. Call it only when complete() is true.
    [[nodiscard]] Result<CtdbCheck> check(const CtdbEntry& entry) const;

    /// Finds the changes that repair the rip at a shift from the repair data of an entry: the first
    /// rows of the file at CtdbEntry::parity_url (ctdb_parity_bytes()). It fails with invalid_argument
    /// when has_syndromes() is false or the data size is not a whole number of rows, with unsupported
    /// as check() does, and with conflict when the data is not the data of the entry.
    [[nodiscard]] Result<CtdbRepair> repair(const CtdbEntry& entry, std::int32_t shift,
                                            std::span<const std::uint8_t> parity) const;

    /// Makes a submission of the rip. `lookup` is the answer of the lookup (it can be empty). It fails
    /// with invalid_argument when has_syndromes() is false, and with unsupported when a track is too
    /// short for its checksum. Call it only when complete() is true.
    [[nodiscard]] Result<CtdbSubmission> submission(const CtdbData& lookup, const CtdbSubmitInfo& info) const;

private:
    /// The ranges of one track, in bytes from the start of the audio.
    struct Track {
        int number{0};
        std::int64_t a{0};               ///< The first byte of the checksum with no shift.
        std::int64_t b{0};               ///< The byte after the last byte of the checksum with no shift.
        bool usable{false};              ///< True when the track is long enough.
        Crc32 core;                      ///< The CRC-32 of the bytes from a + window to b - window.
        std::vector<std::uint8_t> head;  ///< The bytes from a - window to a + window.
        std::vector<std::uint8_t> tail;  ///< The bytes from b - window to b + window.
    };

    /// Gives the checksums of one track at each shift from -window to window.
    [[nodiscard]] std::vector<std::uint32_t> all_shifts(const Track& t) const;

    /// Adds the 16-bit words of the audio from byte `pos` to the syndromes.
    void add_words(std::span<const std::uint8_t> audio, std::int64_t pos);

    /// Gives the word at an index, from the kept edges of the audio.
    [[nodiscard]] std::uint16_t edge_word(std::int64_t index) const;

    /// Gives the first n syndromes of a column at a shift.
    void column_syndromes(std::int32_t column, std::int32_t shift, int n, std::span<std::uint16_t> out) const;

    /// Checks that an entry is for this disc and has syndromes.
    [[nodiscard]] Result<void> check_entry(const CtdbEntry& entry) const;

    std::vector<Track> tracks_;
    Track disc_;
    std::string toc_text_;
    std::int64_t position_{0};
    std::int64_t total_bytes_{0};
    std::int64_t total_words_{0};
    std::int64_t rows_{0};                                                ///< The rows of data in each column (K).
    std::vector<std::array<std::uint16_t, ctdb_max_parity>> remainders_;  ///< The remainder of each column.
    std::vector<std::uint16_t> head_words_;                               ///< The words of the first two rows.
    std::vector<std::uint16_t> tail_words_;                               ///< The words from row K to the end.
    std::int64_t tail_first_{0};           ///< The index of the first word of tail_words_.
    std::optional<std::uint8_t> pending_;  ///< The low byte of a word that is not complete.
};

}  // namespace dc::cd

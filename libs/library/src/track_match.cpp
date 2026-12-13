// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/library/track_match.hpp>

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/library/guest_drive.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <set>
#include <utility>
#include <variant>

namespace dc::library {

namespace {

/// Splits normalized text into its words.
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    usize start = 0;
    while (start < text.size()) {
        const usize end = std::min(text.find(' ', start), text.size());
        if (end > start) {
            words.emplace_back(text.substr(start, end - start));
        }
        start = end + 1;
    }
    return words;
}

/// Joins words with one space.
std::string join(const std::vector<std::string>& words, usize from, usize to) {
    std::string out;
    for (usize i = from; i < to && i < words.size(); ++i) {
        if (!out.empty()) {
            out += ' ';
        }
        out += words[i];
    }
    return out;
}

/// Finds a phrase of words in a list of words. Gives the index of its first word, or words.size().
usize find_phrase(const std::vector<std::string>& words, std::string_view phrase) {
    const auto parts = words_of(phrase);
    if (parts.empty() || parts.size() > words.size()) {
        return words.size();
    }
    for (usize i = 0; i + parts.size() <= words.size(); ++i) {
        if (std::equal(parts.begin(), parts.end(), words.begin() + static_cast<ssize>(i))) {
            return i;
        }
    }
    return words.size();
}

/// Removes the first phrase of a list from the words. Gives true when one was removed, and the index
/// where it was.
bool remove_any(std::vector<std::string>& words, std::span<const std::string_view> phrases, usize& at) {
    for (const auto phrase : phrases) {
        const usize i = find_phrase(words, phrase);
        if (i < words.size()) {
            words.erase(words.begin() + static_cast<ssize>(i),
                        words.begin() + static_cast<ssize>(i + words_of(phrase).size()));
            at = i;
            return true;
        }
    }
    return false;
}

/// Tells if a word is a number, for example the year of a remaster.
bool is_number(const std::string& word) {
    return !word.empty() && std::all_of(word.begin(), word.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/// The mix and the edit that one bracket group names.
struct VersionWords {
    bool recognized{false};        ///< True when the group names a mix or an edit.
    std::optional<MixKind> mix;    ///< The mix, when the group names one.
    std::string remixer;           ///< The person of a remix.
    std::string other;             ///< The words of MixKind::other.
    std::optional<EditKind> edit;  ///< The edit, when the group names one.
};

constexpr std::array<std::string_view, 4> acapella_words{"acapella", "a cappella", "acappella", "acapela"};
constexpr std::array<std::string_view, 2> acoustic_words{"acoustic", "unplugged"};
constexpr std::array<std::string_view, 3> remaster_words{"remastered", "remaster", "digitally remastered"};
constexpr std::array<std::string_view, 3> clean_words{"clean", "dirty", "explicit"};
constexpr std::array<std::string_view, 10> radio_words{"radio edit",  "radio mix",  "radio version", "single version",
                                                       "single edit", "short edit", "short mix",     "short version",
                                                       "7 inch",      "7 mix"};
constexpr std::array<std::string_view, 9> extended_words{"extended mix", "extended version", "extended edit",
                                                         "extended",     "club mix",         "12 inch",
                                                         "12 mix",       "long version",     "full length"};
constexpr std::array<std::string_view, 5> original_words{"original mix", "original version", "album version",
                                                         "album mix", "original"};
constexpr std::array<std::string_view, 14> remix_words{"remix", "rmx", "rework", "re work", "bootleg",
                                                       "flip",  "vip", "mashup", "mash up", "re edit",
                                                       "edit",  "dub", "mix",    "version"};

/// Reads the mix and the edit from the normalized text of one group.
VersionWords classify(const std::string& normalized) {
    VersionWords v;
    auto words = words_of(normalized);
    if (words.empty()) {
        return v;
    }
    usize at = 0;
    if (remove_any(words, acapella_words, at)) {
        v.mix = MixKind::acapella;
    } else if (find_phrase(words, "instrumental") < words.size()) {
        v.mix = MixKind::instrumental;
        words.erase(words.begin() + static_cast<ssize>(find_phrase(words, "instrumental")));
    } else if (remove_any(words, acoustic_words, at)) {
        v.mix = MixKind::acoustic;
    } else if (find_phrase(words, "live") < words.size()) {
        v.mix = MixKind::live;
        words.clear();  // "Live at Wembley 1986": the place and the year are not a different version.
    }
    if (remove_any(words, remaster_words, at)) {
        v.edit = EditKind::remaster;
        std::erase_if(words, is_number);
    } else if (remove_any(words, radio_words, at)) {
        v.edit = EditKind::radio;
    } else if (remove_any(words, extended_words, at)) {
        v.edit = EditKind::extended;
    } else if (words.size() <= 2 && remove_any(words, clean_words, at)) {
        v.edit = EditKind::clean;
        std::erase(words, std::string("version"));
        std::erase(words, std::string("edit"));
    }
    if (!v.mix && remove_any(words, original_words, at)) {
        v.mix = MixKind::original;
    }
    if (!v.mix) {
        if (remove_any(words, remix_words, at)) {
            v.mix = MixKind::remix;
            v.remixer = join(words, 0, at);
            words.clear();
        } else if (v.edit && !words.empty() && (*v.edit == EditKind::extended || *v.edit == EditKind::radio)) {
            // "Someone Club Mix": the name before the edit words is a remixer.
            v.mix = MixKind::remix;
            v.remixer = join(words, 0, words.size());
            words.clear();
        }
    }
    v.recognized = v.mix.has_value() || v.edit.has_value();
    if (v.recognized && !words.empty() && !v.mix) {
        // Edit words with other words, for example "Radio Edit Demo".
        v.mix = MixKind::other;
        v.other = join(words, 0, words.size());
    }
    return v;
}

/// Tells if normalized text starts with a word that introduces featured artists. Gives the rest.
std::optional<std::string> featured_rest(const std::string& normalized) {
    for (const std::string_view word : {"feat ", "ft ", "featuring "}) {
        if (normalized.starts_with(word)) {
            return normalized.substr(word.size());
        }
    }
    return std::nullopt;
}

/// Adds the names of an artist text to a sorted list.
void add_artists(std::vector<std::string>& to, std::string_view artist) {
    for (auto& name : split_artists(artist)) {
        to.push_back(std::move(name));
    }
    std::sort(to.begin(), to.end());
    to.erase(std::unique(to.begin(), to.end()), to.end());
}

/// Applies the words of one group to the parts.
void apply(TitleParts& parts, const VersionWords& v) {
    if (v.mix && *v.mix != MixKind::original) {
        parts.mix = *v.mix;
        parts.remixer = v.remixer;
        parts.other = v.other;
    }
    if (v.edit) {
        parts.edit = *v.edit;
    }
}

/// Gives the word overlap of two texts: the number of shared words over the number of all words.
f64 overlap(const std::string& a, const std::string& b) {
    const auto wa = words_of(a);
    const auto wb = words_of(b);
    const std::set<std::string> sa(wa.begin(), wa.end());
    const std::set<std::string> sb(wb.begin(), wb.end());
    if (sa.empty() || sb.empty()) {
        return 0.0;
    }
    usize shared = 0;
    for (const auto& w : sa) {
        shared += sb.count(w);
    }
    return static_cast<f64>(shared) / static_cast<f64>(sa.size() + sb.size() - shared);
}

/// Tells if two sorted name lists share a name.
bool share_name(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    for (const auto& name : a) {
        if (std::binary_search(b.begin(), b.end(), name)) {
            return true;
        }
    }
    return false;
}

/// Gives an ISRC with only its letters and digits, in upper case: "GB-AAA-24-00001" is "GBAAA2400001".
std::string clean_isrc(std::string_view isrc) {
    std::string out;
    for (const char c : isrc) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) {
            out += c;
        } else if (c >= 'a' && c <= 'z') {
            out += static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

/// Gives the SHA-256 of a file, or no value when it cannot be read.
std::optional<Sha256Digest> hash_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    Sha256 sha;
    std::vector<u8> buffer(usize{1} << 16);
    while (in) {
        in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<usize>(in.gcount());
        if (got == 0) {
            break;
        }
        sha.update(std::span<const u8>(buffer.data(), got));
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return sha.finish();
}

/// Gives the number of bits that are 1.
int bit_count(u32 v) noexcept {
    v = v - ((v >> 1) & 0x55555555U);
    v = (v & 0x33333333U) + ((v >> 2) & 0x33333333U);
    return static_cast<int>((((v + (v >> 4)) & 0x0F0F0F0FU) * 0x01010101U) >> 24);
}

/// Changes a match by tags with the result of the fingerprint compare.
std::optional<MatchKind> with_sound(std::optional<MatchKind> by_tags, const FingerprintMatch& sound, bool same_length,
                                    const MatchOptions& options) {
    if (sound.coverage >= options.fingerprint_same) {
        return same_length ? MatchKind::same_recording : MatchKind::other_edit;
    }
    if (sound.coverage >= options.fingerprint_shared) {
        if (by_tags == MatchKind::different_version) {
            return by_tags;
        }
        return MatchKind::other_edit;
    }
    // A different sound: the same name is a different recording.
    if (by_tags == MatchKind::same_recording || by_tags == MatchKind::other_edit) {
        return MatchKind::different_version;
    }
    return by_tags;
}

/// Gives the score of a match kind, with the title overlap for a similar title.
f64 score_of(MatchKind kind, f64 similarity) {
    switch (kind) {
        case MatchKind::same_file: return 1.0;
        case MatchKind::same_recording: return 0.95;
        case MatchKind::other_edit: return 0.8;
        case MatchKind::different_version: return 0.6;
        case MatchKind::similar: return 0.5 * similarity;
    }
    return 0.0;
}

/// Adds the IDs of the rows of a query to a set.
Result<void> add_ids(Library& library, std::string_view sql, db::Value value, std::set<TrackId>& ids) {
    auto rows = library.connection().query(sql, {std::move(value)});
    if (!rows) {
        return rows.error();
    }
    for (const auto& row : rows.value().rows) {
        if (const auto* id = std::get_if<s64>(&row[0])) {
            ids.insert(*id);
        }
    }
    return {};
}

}  // namespace

/// Gives text for a compare.
std::string normalize_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool space = true;
    const auto put_space = [&] {
        if (!space) {
            out += ' ';
            space = true;
        }
    };
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')) {
            out += c;
            space = false;
        } else if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c - 'A' + 'a');
            space = false;
        } else if (c == '\'') {
            // "Don't" and "Dont" are the same word.
        } else if (c == '&') {
            put_space();
            out += "and";
            space = false;
            put_space();
        } else {
            put_space();
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Splits an artist text into normalized names.
std::vector<std::string> split_artists(std::string_view artist) {
    std::string text(artist);
    for (char& c : text) {
        if (c == ',' || c == ';' || c == '/' || c == '&') {
            c = '|';
        }
    }
    std::vector<std::string> names;
    usize start = 0;
    while (start <= text.size()) {
        const usize end = std::min(text.find('|', start), text.size());
        auto words = words_of(normalize_text(std::string_view(text).substr(start, end - start)));
        std::vector<std::string> name;
        for (const auto& w : words) {
            if (w == "x" || w == "vs" || w == "feat" || w == "ft" || w == "featuring" || w == "and") {
                if (!name.empty()) {
                    names.push_back(join(name, 0, name.size()));
                }
                name.clear();
            } else {
                name.push_back(w);
            }
        }
        if (!name.empty()) {
            names.push_back(join(name, 0, name.size()));
        }
        start = end + 1;
    }
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

/// Splits a title into its base, its mix, its edit and its featured artists.
TitleParts parse_title(std::string_view title) {
    TitleParts parts;
    std::string base;
    // Take the bracket groups out of the title.
    usize i = 0;
    while (i < title.size()) {
        const char open = title[i];
        if (open == '(' || open == '[' || open == '{') {
            const char close = open == '(' ? ')' : (open == '[' ? ']' : '}');
            const usize end = title.find(close, i + 1);
            if (end != std::string_view::npos) {
                const std::string group = normalize_text(title.substr(i + 1, end - i - 1));
                if (auto rest = featured_rest(group)) {
                    add_artists(parts.featured, *rest);
                    i = end + 1;
                    continue;
                }
                const VersionWords v = classify(group);
                if (v.recognized) {
                    apply(parts, v);
                    i = end + 1;
                    continue;
                }
                base += ' ';
                base += title.substr(i + 1, end - i - 1);
                base += ' ';
                i = end + 1;
                continue;
            }
        }
        base += open;
        ++i;
    }
    // "Song - Someone Remix": a suffix after " - " with mix words.
    if (const usize dash = base.rfind(" - "); dash != std::string::npos) {
        const VersionWords v = classify(normalize_text(std::string_view(base).substr(dash + 3)));
        if (v.recognized) {
            apply(parts, v);
            base.resize(dash);
        }
    }
    auto words = words_of(normalize_text(base));
    for (usize w = 0; w < words.size(); ++w) {
        if (words[w] == "feat" || words[w] == "ft" || words[w] == "featuring") {
            add_artists(parts.featured, join(words, w + 1, words.size()));
            words.resize(w);
            break;
        }
    }
    parts.base = join(words, 0, words.size());
    return parts;
}

/// Gives the lookup keys of fingerprint items.
std::vector<u32> fingerprint_keys(std::span<const u32> items, usize stride) {
    std::vector<u32> keys;
    stride = std::max<usize>(stride, 1);
    keys.reserve(items.size() / stride + 1);
    for (usize i = 0; i < items.size(); i += stride) {
        keys.push_back(items[i] >> 12);
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

/// Compares two fingerprints at each alignment and gives the best.
FingerprintMatch compare_fingerprints(std::span<const u32> a, std::span<const u32> b, s32 max_offset) {
    FingerprintMatch best;
    if (a.empty() || b.empty()) {
        return best;
    }
    const auto na = static_cast<s64>(a.size());
    const auto nb = static_cast<s64>(b.size());
    const s64 low = max_offset < 0 ? -(na - 1) : -std::min<s64>(max_offset, na - 1);
    const s64 high = max_offset < 0 ? nb - 1 : std::min<s64>(max_offset, nb - 1);
    const auto shorter = static_cast<f64>(std::min(na, nb));
    s64 best_good = -1;
    for (s64 offset = low; offset <= high; ++offset) {
        const s64 start = std::max<s64>(0, -offset);
        const s64 end = std::min(na, nb - offset);
        if (end <= start) {
            continue;
        }
        s64 good = 0;
        s64 errors = 0;
        for (s64 i = start; i < end; ++i) {
            const int e = bit_count(a[static_cast<usize>(i)] ^ b[static_cast<usize>(i + offset)]);
            errors += e;
            good += e <= 6 ? 1 : 0;
        }
        if (good > best_good) {
            best_good = good;
            best.offset = static_cast<s32>(offset);
            best.coverage = static_cast<f64>(good) / shorter;
            best.similarity = 1.0 - static_cast<f64>(errors) / (32.0 * static_cast<f64>(end - start));
        }
    }
    return best;
}

/// Gives the English name of a match kind.
const char* to_string(MatchKind kind) noexcept {
    switch (kind) {
        case MatchKind::same_file: return "same file";
        case MatchKind::same_recording: return "same recording";
        case MatchKind::other_edit: return "other edit";
        case MatchKind::different_version: return "different version";
        case MatchKind::similar: return "similar";
    }
    return "unknown";
}

/// Gives the match source of a guest file.
MatchSource match_source(const GuestFile& file) {
    MatchSource source;
    source.title = file.title;
    source.artist = file.artist;
    source.isrc = file.isrc;
    source.length_ms = file.length_ms;
    source.size = file.size;
    source.path = file.path;
    source.fingerprint = file.fingerprint;
    return source;
}

/// Compares a song with a track by the tags and the length.
std::optional<MatchKind> compare_track(const MatchSource& source, const Track& track, const MatchOptions& options) {
    if (!clean_isrc(source.isrc).empty() && clean_isrc(source.isrc) == clean_isrc(track.isrc)) {
        return MatchKind::same_recording;
    }
    const TitleParts a = parse_title(source.title);
    const TitleParts b = parse_title(track.title);
    std::vector<std::string> artists_a = split_artists(source.artist);
    std::vector<std::string> artists_b = split_artists(track.artist);
    for (const auto& f : a.featured) {
        artists_a.push_back(f);
    }
    for (const auto& f : b.featured) {
        artists_b.push_back(f);
    }
    std::sort(artists_a.begin(), artists_a.end());
    std::sort(artists_b.begin(), artists_b.end());
    const bool artists_known = !artists_a.empty() && !artists_b.empty();
    const bool same_artist = !artists_known || share_name(artists_a, artists_b);
    if (!same_artist || a.base.empty()) {
        return std::nullopt;
    }
    if (a.base == b.base) {
        const bool same_mix = a.mix == b.mix && a.remixer == b.remixer && a.other == b.other;
        if (!same_mix) {
            return MatchKind::different_version;
        }
        const bool lengths_known = source.length_ms > 0 && track.length_ms > 0;
        const bool same_length =
            !lengths_known || std::llabs(source.length_ms - track.length_ms) <= options.length_tolerance_ms;
        if (a.edit == b.edit && same_length) {
            return MatchKind::same_recording;
        }
        return MatchKind::other_edit;
    }
    if (artists_known && overlap(a.base, b.base) >= options.min_similarity) {
        return MatchKind::similar;
    }
    return std::nullopt;
}

/// Finds the tracks in each library that match a song.
Result<std::vector<LibraryMatch>> find_library_matches(std::span<Library* const> libraries, const MatchSource& source,
                                                       const MatchOptions& options) {
    std::vector<LibraryMatch> matches;
    std::optional<std::optional<Sha256Digest>> source_hash;
    TitleParts parts = parse_title(source.title);
    std::string query = parts.base;
    if (query.empty() && !source.path.empty()) {
        query = normalize_text(path_to_utf8(source.path.stem()));
    }
    for (usize index = 0; index < libraries.size(); ++index) {
        Library* library = libraries[index];
        if (library == nullptr) {
            continue;
        }
        std::set<TrackId> ids;
        if (!source.isrc.empty()) {
            // The two common forms of an ISRC: with and without the hyphens.
            for (const std::string& form : {source.isrc, clean_isrc(source.isrc)}) {
                if (auto added = add_ids(*library, "SELECT id FROM track WHERE isrc = ?", form, ids); !added) {
                    return added.error();
                }
            }
        }
        if (options.compare_hashes && source.size > 0) {
            if (auto added = add_ids(*library, "SELECT id FROM track WHERE file_size = ?", source.size, ids); !added) {
                return added.error();
            }
        }
        if (!source.fingerprint.empty()) {
            auto found = library->fingerprint_candidates(fingerprint_keys(source.fingerprint, 1), 20);
            if (!found) {
                return found.error();
            }
            for (const auto& candidate : found.value()) {
                ids.insert(candidate.track);
            }
        }
        if (!query.empty()) {
            SearchOptions search;
            search.limit = options.max_candidates;
            auto found = library->search(query, search);
            if (!found) {
                return found.error();
            }
            ids.insert(found.value().begin(), found.value().end());
        }
        int read = 0;
        for (const TrackId id : ids) {
            if (++read > options.max_candidates * 2) {
                break;
            }
            auto track = library->find_track(id);
            if (!track) {
                return track.error();
            }
            if (!track.value()) {
                continue;
            }
            const Track& t = *track.value();
            std::optional<MatchKind> kind;
            if (options.compare_hashes && source.size > 0 && t.file_size == source.size && !source.path.empty()) {
                if (!source_hash) {
                    source_hash = hash_file(source.path);
                }
                const auto other = *source_hash ? hash_file(t.path) : std::nullopt;
                if (other && *other == **source_hash) {
                    kind = MatchKind::same_file;
                }
            }
            std::optional<f64> coverage;
            if (!kind) {
                kind = compare_track(source, t, options);
                if (!source.fingerprint.empty()) {
                    auto stored = library->fingerprint(id);
                    if (!stored) {
                        return stored.error();
                    }
                    if (stored.value() && !stored.value()->items.empty()) {
                        const auto sound = compare_fingerprints(source.fingerprint, stored.value()->items);
                        const bool lengths_known = source.length_ms > 0 && t.length_ms > 0;
                        const bool same_length =
                            !lengths_known || std::llabs(source.length_ms - t.length_ms) <= options.length_tolerance_ms;
                        kind = with_sound(kind, sound, same_length, options);
                        coverage = sound.coverage;
                    }
                }
            }
            if (!kind) {
                continue;
            }
            const f64 similarity = overlap(parts.base, parse_title(t.title).base);
            matches.push_back({index, id, *kind, score_of(*kind, similarity), t.title, t.artist, coverage});
        }
    }
    std::stable_sort(matches.begin(), matches.end(),
                     [](const LibraryMatch& x, const LibraryMatch& y) { return x.score > y.score; });
    return matches;
}

/// Finds the matches of each file of a guest catalog.
Result<std::vector<std::vector<LibraryMatch>>> match_guest_catalog(std::span<Library* const> libraries,
                                                                   const GuestCatalog& catalog,
                                                                   const MatchOptions& options) {
    std::vector<std::vector<LibraryMatch>> all;
    all.reserve(catalog.files.size());
    for (const auto& file : catalog.files) {
        auto matches = find_library_matches(libraries, match_source(file), options);
        if (!matches) {
            return matches.error();
        }
        all.push_back(std::move(matches).value());
    }
    return all;
}

/// Tells if the matches have the song already.
bool already_have(std::span<const LibraryMatch> matches) noexcept {
    return std::any_of(matches.begin(), matches.end(), [](const LibraryMatch& m) {
        return m.kind == MatchKind::same_file || m.kind == MatchKind::same_recording;
    });
}

}  // namespace dc::library

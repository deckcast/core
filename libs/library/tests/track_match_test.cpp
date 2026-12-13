// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/guest_drive.hpp>
#include <deckcast/library/library.hpp>
#include <deckcast/library/track_match.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "library_test_util.hpp"

using dc::usize;
using dc::library::EditKind;
using dc::library::Library;
using dc::library::MatchKind;
using dc::library::MatchSource;
using dc::library::MixKind;
using dc::library::parse_title;
using dc::library::Track;
using dc::library::test::open_memory;

namespace {

/// Makes a source with a title, an artist and a length.
MatchSource source(const std::string& title, const std::string& artist, dc::s64 length_ms = 0) {
    MatchSource s;
    s.title = title;
    s.artist = artist;
    s.length_ms = length_ms;
    return s;
}

/// Makes a track with a title, an artist and a length.
Track track(const std::string& title, const std::string& artist, dc::s64 length_ms = 0) {
    Track t;
    t.path = "/music/" + title + ".mp3";
    t.title = title;
    t.artist = artist;
    t.length_ms = length_ms;
    return t;
}

}  // namespace

/// Normalized text has lower case, no punctuation, and "and" for "&".
TEST(TrackMatch, NormalizeText) {
    EXPECT_EQ(dc::library::normalize_text("  Don't Stop -- Me Now!! "), "dont stop me now");
    EXPECT_EQ(dc::library::normalize_text("Simon & Garfunkel"), "simon and garfunkel");
    EXPECT_EQ(dc::library::normalize_text("Beyonc\xC3\xA9"), "beyonc\xC3\xA9");
}

/// The artist text splits at the usual separators.
TEST(TrackMatch, SplitArtists) {
    EXPECT_EQ(dc::library::split_artists("Calvin Harris feat. Rihanna"),
              (std::vector<std::string>{"calvin harris", "rihanna"}));
    EXPECT_EQ(dc::library::split_artists("A, B & C x D vs. E"), (std::vector<std::string>{"a", "b", "c", "d", "e"}));
    EXPECT_TRUE(dc::library::split_artists("").empty());
}

/// The parser finds the base title, the mix, the remixer, the edit and the featured artists.
TEST(TrackMatch, ParseTitle) {
    auto p = parse_title("Song (feat. B) [Someone Remix] (Radio Edit)");
    EXPECT_EQ(p.base, "song");
    EXPECT_EQ(p.mix, MixKind::remix);
    EXPECT_EQ(p.remixer, "someone");
    EXPECT_EQ(p.edit, EditKind::radio);
    EXPECT_EQ(p.featured, std::vector<std::string>{"b"});

    p = parse_title("Song - Original Mix");
    EXPECT_EQ(p.base, "song");
    EXPECT_EQ(p.mix, MixKind::original);
    EXPECT_EQ(p.edit, EditKind::none);

    p = parse_title("Song (Extended Mix)");
    EXPECT_EQ(p.mix, MixKind::original);
    EXPECT_EQ(p.edit, EditKind::extended);

    p = parse_title("Song (Armand Club Mix)");
    EXPECT_EQ(p.mix, MixKind::remix);
    EXPECT_EQ(p.remixer, "armand");
    EXPECT_EQ(p.edit, EditKind::extended);

    p = parse_title("Song - 2011 Remastered");
    EXPECT_EQ(p.base, "song");
    EXPECT_EQ(p.edit, EditKind::remaster);

    p = parse_title("Song (Live at Wembley 1986)");
    EXPECT_EQ(p.mix, MixKind::live);

    p = parse_title("(I Can't Get No) Satisfaction");
    EXPECT_EQ(p.base, "i cant get no satisfaction");
    EXPECT_EQ(p.mix, MixKind::original);

    p = parse_title("Song ft. C (VIP)");
    EXPECT_EQ(p.base, "song");
    EXPECT_EQ(p.mix, MixKind::remix);
    EXPECT_EQ(p.featured, std::vector<std::string>{"c"});

    p = parse_title("Song (Instrumental)");
    EXPECT_EQ(p.mix, MixKind::instrumental);
    EXPECT_EQ(parse_title("Song (Acapella)").mix, MixKind::acapella);
    EXPECT_EQ(parse_title("Song (Clean)").edit, EditKind::clean);
}

/// The same title and artist with the same mix and length is the same recording. "Original Mix" and
/// no mix words are the same.
TEST(TrackMatch, SameRecording) {
    EXPECT_EQ(
        dc::library::compare_track(source("Song (Original Mix)", "Artist", 300000), track("Song", "artist", 301500)),
        MatchKind::same_recording);
    EXPECT_EQ(dc::library::compare_track(source("Song", "Artist feat. B"), track("Song (feat. B)", "Artist")),
              MatchKind::same_recording);
}

/// A remix is a different version of the original, and two remixes are different versions.
TEST(TrackMatch, RemixIsDistinct) {
    EXPECT_EQ(dc::library::compare_track(source("Song (Someone Remix)", "Artist"), track("Song", "Artist")),
              MatchKind::different_version);
    EXPECT_EQ(
        dc::library::compare_track(source("Song (Someone Remix)", "Artist"), track("Song (Other Remix)", "Artist")),
        MatchKind::different_version);
    EXPECT_EQ(
        dc::library::compare_track(source("Song (Someone Remix)", "Artist"), track("Song - Someone Remix", "Artist")),
        MatchKind::same_recording);
    EXPECT_EQ(dc::library::compare_track(source("Song (Instrumental)", "Artist"), track("Song", "Artist")),
              MatchKind::different_version);
}

/// A different edit or a different length of one mix is another edit, not the same recording.
TEST(TrackMatch, OtherEdit) {
    EXPECT_EQ(dc::library::compare_track(source("Song (Radio Edit)", "Artist"), track("Song (Extended Mix)", "Artist")),
              MatchKind::other_edit);
    EXPECT_EQ(dc::library::compare_track(source("Song", "Artist", 200000), track("Song", "Artist", 260000)),
              MatchKind::other_edit);
    EXPECT_EQ(dc::library::compare_track(source("Song (Someone Remix) [Radio Edit]", "Artist"),
                                         track("Song (Someone Remix)", "Artist")),
              MatchKind::other_edit);
}

/// A similar title of the same artist is similar. A different artist or title is no match. The ISRC wins.
TEST(TrackMatch, SimilarAndNone) {
    EXPECT_EQ(dc::library::compare_track(source("Love Song Tonight", "Artist"), track("Love Song", "Artist")),
              MatchKind::similar);
    EXPECT_FALSE(dc::library::compare_track(source("Song", "Artist"), track("Song", "Somebody Else")).has_value());
    EXPECT_FALSE(dc::library::compare_track(source("Song", "Artist"), track("Other", "Artist")).has_value());
    auto with_isrc = source("Totally Different", "Nobody");
    with_isrc.isrc = "GB-AAA-24-00001";
    auto t = track("Song", "Artist");
    t.isrc = "GBAAA2400001";
    EXPECT_EQ(dc::library::compare_track(with_isrc, t), MatchKind::same_recording);
}

/// The search across two libraries finds the same file by its hash, the same recording, and the remix
/// as a different version. already_have() is true only for the same file or recording.
TEST(TrackMatch, FindsInLibraries) {
    auto club = open_memory();
    auto home = open_memory();
    ASSERT_TRUE(club && home);
    const auto folder = std::filesystem::temp_directory_path() / "dc_library_track_match";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder);
    const auto guest_path = folder / "guest.mp3";
    const auto owned_path = folder / "owned.mp3";
    std::ofstream(guest_path, std::ios::binary) << "the same bytes of audio";
    std::ofstream(owned_path, std::ios::binary) << "the same bytes of audio";

    Track owned = track("Request", "Guest Band", 180000);
    owned.path = owned_path;
    owned.file_size = static_cast<dc::s64>(std::filesystem::file_size(owned_path));
    owned.title = "Some Other Name";  // Only the hash can find it.
    const auto owned_id = club->add_track(owned);
    ASSERT_TRUE(owned_id.ok());
    const auto remix_id = club->add_track(track("Request (DJ Someone Remix)", "Guest Band", 240000));
    ASSERT_TRUE(remix_id.ok());
    const auto other_id = home->add_track(track("Request", "Guest Band", 181000));
    ASSERT_TRUE(other_id.ok());
    ASSERT_TRUE(home->add_track(track("Unrelated", "Guest Band")).ok());

    MatchSource s = source("Request", "Guest Band", 180000);
    s.path = guest_path;
    s.size = static_cast<dc::s64>(std::filesystem::file_size(guest_path));
    std::vector<Library*> libraries{club.get(), home.get()};
    auto matches = dc::library::find_library_matches(libraries, s);
    ASSERT_TRUE(matches.ok()) << matches.error().message;
    ASSERT_EQ(matches.value().size(), 3U);
    EXPECT_EQ(matches.value()[0].kind, MatchKind::same_file);
    EXPECT_EQ(matches.value()[0].track, owned_id.value());
    EXPECT_EQ(matches.value()[0].library, 0U);
    EXPECT_EQ(matches.value()[1].kind, MatchKind::same_recording);
    EXPECT_EQ(matches.value()[1].library, 1U);
    EXPECT_EQ(matches.value()[1].track, other_id.value());
    EXPECT_EQ(matches.value()[2].kind, MatchKind::different_version);
    EXPECT_EQ(matches.value()[2].track, remix_id.value());
    EXPECT_TRUE(dc::library::already_have(matches.value()));

    // The remix of the guest is new: the library has only the original.
    auto remix_matches = dc::library::find_library_matches(std::vector<Library*>{home.get()},
                                                           source("Request (Fresh Remix)", "Guest Band", 300000));
    ASSERT_TRUE(remix_matches.ok());
    ASSERT_EQ(remix_matches.value().size(), 1U);
    EXPECT_EQ(remix_matches.value()[0].kind, MatchKind::different_version);
    EXPECT_FALSE(dc::library::already_have(remix_matches.value()));
    std::filesystem::remove_all(folder, ec);
}

/// match_guest_catalog() gives one list for each file, in the order of the catalog.
TEST(TrackMatch, MatchesCatalog) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    ASSERT_TRUE(lib->add_track(track("Known", "Band")).ok());
    dc::library::GuestCatalog catalog;
    dc::library::GuestFile known;
    known.title = "Known";
    known.artist = "Band";
    dc::library::GuestFile unknown;
    unknown.title = "Brand New";
    unknown.artist = "Band";
    catalog.files = {known, unknown};
    auto all = dc::library::match_guest_catalog(std::vector<Library*>{lib.get()}, catalog);
    ASSERT_TRUE(all.ok());
    ASSERT_EQ(all.value().size(), 2U);
    EXPECT_TRUE(dc::library::already_have(all.value()[0]));
    EXPECT_TRUE(all.value()[1].empty());
}

namespace {

/// Gives random fingerprint items from a seed.
std::vector<dc::u32> random_items(dc::u32 seed, usize count) {
    std::vector<dc::u32> items(count);
    dc::u32 x = seed * 2654435761U + 1;
    for (auto& item : items) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        item = x;
    }
    return items;
}

/// Gives the items with two changed bits in each item, as a different encoding of the same sound gives.
std::vector<dc::u32> reencoded(std::vector<dc::u32> items) {
    for (usize i = 0; i < items.size(); ++i) {
        items[i] ^= (1U << (i % 32)) | (1U << ((i * 7 + 3) % 32));
    }
    return items;
}

}  // namespace

/// The compare finds the alignment and the coverage of the same sound, and none for a different sound.
TEST(Fingerprints, Compare) {
    const auto a = random_items(1, 900);
    auto b = reencoded(a);
    b.erase(b.begin(), b.begin() + 5);  // b starts 5 items later.
    const auto same = dc::library::compare_fingerprints(a, b);
    EXPECT_GT(same.coverage, 0.95);
    EXPECT_GT(same.similarity, 0.9);
    EXPECT_EQ(same.offset, -5);

    const auto other = dc::library::compare_fingerprints(a, random_items(2, 900));
    EXPECT_LT(other.coverage, 0.05);

    // An edit that keeps the first half of the sound.
    auto edit = a;
    const auto tail = random_items(3, 450);
    std::copy(tail.begin(), tail.end(), edit.begin() + 450);
    const auto half = dc::library::compare_fingerprints(a, edit, 40);
    EXPECT_GT(half.coverage, 0.45);
    EXPECT_LT(half.coverage, 0.55);

    EXPECT_EQ(dc::library::compare_fingerprints({}, a).coverage, 0.0);
    const auto keys = dc::library::fingerprint_keys(a, 6);
    EXPECT_LE(keys.size(), 150U);
    EXPECT_TRUE(std::is_sorted(keys.begin(), keys.end()));
}

/// Runs the fingerprint storage tests on each back end.
class FingerprintStore : public dc::library::test::BackendTest {};

/// The library keeps, gives, replaces and removes the fingerprint of a track, and finds tracks by keys.
TEST_P(FingerprintStore, KeepAndFind) {
    auto lib = open_library();
    ASSERT_TRUE(lib);
    const auto first = lib->add_track(track("One", "Band"));
    const auto second = lib->add_track(track("Two", "Band"));
    ASSERT_TRUE(first.ok() && second.ok());
    auto missing = lib->tracks_without_fingerprint();
    ASSERT_TRUE(missing.ok());
    EXPECT_EQ(missing.value(), (std::vector<dc::library::TrackId>{first.value(), second.value()}));

    dc::library::TrackFingerprint fp;
    fp.algorithm = 1;
    fp.item_ms = 124;
    fp.duration_ms = 120000;
    fp.items = random_items(7, 900);
    ASSERT_TRUE(lib->set_fingerprint(first.value(), fp).ok());
    ASSERT_TRUE(lib->set_fingerprint(first.value(), fp).ok());  // A second write replaces the first.
    auto read = lib->fingerprint(first.value());
    ASSERT_TRUE(read.ok()) << read.error().message;
    ASSERT_TRUE(read.value().has_value());
    EXPECT_EQ(*read.value(), fp);
    missing = lib->tracks_without_fingerprint();
    ASSERT_TRUE(missing.ok());
    EXPECT_EQ(missing.value(), std::vector<dc::library::TrackId>{second.value()});

    dc::library::TrackFingerprint other = fp;
    other.items = random_items(8, 900);
    ASSERT_TRUE(lib->set_fingerprint(second.value(), other).ok());
    const auto query = dc::library::fingerprint_keys(reencoded(fp.items), 1);
    auto found = lib->fingerprint_candidates(query, 5);
    ASSERT_TRUE(found.ok()) << found.error().message;
    ASSERT_FALSE(found.value().empty());
    EXPECT_EQ(found.value()[0].track, first.value());
    EXPECT_GT(found.value()[0].hits, 5);
    if (found.value().size() > 1) {
        EXPECT_GT(found.value()[0].hits, found.value()[1].hits);
    }

    ASSERT_TRUE(lib->remove_fingerprint(first.value()).ok());
    read = lib->fingerprint(first.value());
    ASSERT_TRUE(read.ok());
    EXPECT_FALSE(read.value().has_value());
    EXPECT_EQ(lib->set_fingerprint(9999, fp).error().code, dc::ErrorCode::not_found);

    // Removing a track removes its fingerprint and keys.
    ASSERT_TRUE(lib->remove_track(second.value()).ok());
    found = lib->fingerprint_candidates(dc::library::fingerprint_keys(other.items, 1), 5);
    ASSERT_TRUE(found.ok());
    EXPECT_TRUE(found.value().empty());
}

INSTANTIATE_TEST_SUITE_P(Backends, FingerprintStore, dc::library::test::all_backends(),
                         dc::library::test::backend_name);

/// The sound decides when both sides have a fingerprint: wrong tags with the same sound are the same
/// recording, the same tags with a different sound are a different version, and a remix with its own
/// sound is never the original.
TEST(Fingerprints, SoundDecidesTheMatch) {
    auto lib = open_memory();
    ASSERT_TRUE(lib);
    const auto original_items = random_items(11, 900);
    const auto remix_items = random_items(12, 900);
    dc::library::TrackFingerprint fp;
    fp.items = original_items;
    fp.duration_ms = 120000;

    // The library has the original with wrong tags, and a different song with the same name.
    const auto mislabeled = lib->add_track(track("Track 01", "Unknown Artist", 200000));
    const auto namesake = lib->add_track(track("Request", "Guest Band", 200000));
    ASSERT_TRUE(mislabeled.ok() && namesake.ok());
    ASSERT_TRUE(lib->set_fingerprint(mislabeled.value(), fp).ok());
    fp.items = random_items(13, 900);
    ASSERT_TRUE(lib->set_fingerprint(namesake.value(), fp).ok());

    std::vector<Library*> libraries{lib.get()};
    MatchSource song = source("Request", "Guest Band", 200000);
    song.fingerprint = reencoded(original_items);
    auto matches = dc::library::find_library_matches(libraries, song);
    ASSERT_TRUE(matches.ok()) << matches.error().message;
    ASSERT_EQ(matches.value().size(), 2U);
    EXPECT_EQ(matches.value()[0].track, mislabeled.value());
    EXPECT_EQ(matches.value()[0].kind, MatchKind::same_recording);
    ASSERT_TRUE(matches.value()[0].audio_coverage.has_value());
    EXPECT_GT(*matches.value()[0].audio_coverage, 0.9);
    EXPECT_EQ(matches.value()[1].track, namesake.value());
    EXPECT_EQ(matches.value()[1].kind, MatchKind::different_version);
    EXPECT_TRUE(dc::library::already_have(matches.value()));

    MatchSource remix = source("Request (Fresh Remix)", "Guest Band", 260000);
    remix.fingerprint = remix_items;
    auto remix_matches = dc::library::find_library_matches(libraries, remix);
    ASSERT_TRUE(remix_matches.ok());
    EXPECT_FALSE(dc::library::already_have(remix_matches.value()));
}

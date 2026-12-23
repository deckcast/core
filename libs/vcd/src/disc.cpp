// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/vcd/disc.hpp>

#include <algorithm>

namespace dc::vcd {

namespace {

/// Collects the problems of a disc.
class DiscCheck {
public:
    /// Makes the check of a disc.
    explicit DiscCheck(const Disc& disc) : disc_(disc) {}

    /// Runs all checks.
    std::vector<Problem> run();

private:
    /// Adds an error when a condition is not true.
    void need(bool good, const std::string& text) {
        if (!good) {
            problems_.push_back({Problem::Level::error, text});
        }
    }
    /// Adds a warning when a condition is not true.
    void want(bool good, const std::string& text) {
        if (!good) {
            problems_.push_back({Problem::Level::warning, text});
        }
    }
    /// Checks the names and the numbers of the disc.
    void check_names();
    /// Checks the tracks and their entries.
    void check_tracks();
    /// Checks a play item of a list.
    void check_item(const PlayRef& item, const std::string& where);
    /// Checks a link of a list.
    void check_link(const Link& link, const std::string& where) {
        need(!link.list || *link.list < disc_.lists.size(), where + " goes to a list that is not there");
    }
    /// Checks a play list.
    void check(const PlayList& list, const std::string& where);
    /// Checks a selection list.
    void check(const SelectionList& list, const std::string& where);
    /// Checks an end list.
    void check(const EndList& list, const std::string& where);

    const Disc& disc_;
    std::vector<Problem> problems_;
};

/// Tells if a text has only the characters A-Z, 0-9 and _.
bool d_characters(const std::string& text) noexcept {
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
}

/// Checks the album ID, the label, the disc numbers and the restriction.
void DiscCheck::check_names() {
    need(d_characters(disc_.album) && disc_.album.size() <= 16,
         "The album ID can have at most 16 characters: A to Z, 0 to 9 and _");
    want(d_characters(disc_.label) && disc_.label.size() <= 32,
         "The volume label can have at most 32 characters: A to Z, 0 to 9 and _");
    need(disc_.disc_number >= 1 && disc_.disc_number <= disc_.disc_count,
         "The disc number must be 1 to the number of discs in the album");
    need(disc_.restriction <= 3, "The viewing restriction must be 0 to 3");
}

/// Checks the counts of tracks, segment items and entries, and the order of the entries.
void DiscCheck::check_tracks() {
    need(!disc_.tracks.empty(), "The disc has no track. It needs at least one");
    need(disc_.tracks.size() <= kMaxTracks, "The disc has more than 98 tracks");
    need(disc_.segments.size() <= kMaxSegments, "The disc has more than 1980 segment items");
    usize entries = 0;
    for (usize i = 0; i < disc_.tracks.size(); ++i) {
        const auto& times = disc_.tracks[i].entries;
        const std::string name = "Track " + std::to_string(i + 1);
        entries += times.size() + 1;
        need(times.size() < kMaxTrackEntries, name + " has more than 98 entries");
        need(std::is_sorted(times.begin(), times.end()) && (times.empty() || times.front() > 0),
             name + " has entries that are not in order");
    }
    need(entries <= kMaxEntries, "The disc has more than 500 entries");
}

/// Checks that the track, the entry or the segment item is there.
void DiscCheck::check_item(const PlayRef& item, const std::string& where) {
    switch (item.kind) {
        case PlayRef::Kind::nothing: break;
        case PlayRef::Kind::track:
            need(item.item < disc_.tracks.size(), where + " plays a track that is not there");
            break;
        case PlayRef::Kind::entry:
            need(item.item < disc_.tracks.size() && item.entry <= disc_.tracks[item.item].entries.size(),
                 where + " plays an entry that is not there");
            break;
        case PlayRef::Kind::segment:
            need(item.item < disc_.segments.size(), where + " plays a segment item that is not there");
            break;
    }
}

/// Checks the number of items and each item.
void DiscCheck::check(const PlayList& list, const std::string& where) {
    need(!list.items.empty() && list.items.size() <= 255, where + " must play 1 to 255 items");
    for (const PlayRef& item : list.items) {
        check_item(item, where);
    }
}

/// Checks the item, the numbers and the links, and the needs of a selection by entry.
void DiscCheck::check(const SelectionList& list, const std::string& where) {
    using Mode = SelectionList::DefaultMode;
    check_item(list.item, where);
    need(list.first_number >= 1 && list.first_number + list.choices.size() <= 100,
         where + " can have the numbers 1 to 99 only");
    need(list.plays <= 127, where + " can play its item at most 127 times");
    for (const Link& link : list.choices) {
        check_link(link, where);
    }
    check_link(list.by_default, where);
    check_link(list.timeout, where);
    // A selection by entry needs one number for each entry of the track.
    if (list.default_mode != Mode::link) {
        const bool track = (list.item.kind == PlayRef::Kind::track || list.item.kind == PlayRef::Kind::entry) &&
                           list.item.item < disc_.tracks.size();
        need(track && disc_.tracks[list.item.item].entries.size() + 1 == list.choices.size(),
             where + " selects by the entry that plays, so it needs a track and one number for each of its entries");
    }
}

/// Checks the picture. Only a Super Video CD can ask for the next disc.
void DiscCheck::check(const EndList& list, const std::string& where) {
    check_item(list.picture, where);
    want(disc_.kind == DiscKind::super_video_cd || (list.next_disc == 0 && list.picture.kind == PlayRef::Kind::nothing),
         where + " asks for the next disc. Only a Super Video CD can do that");
}

/// Checks the disc, then each list with its links and its body.
std::vector<Problem> DiscCheck::run() {
    check_names();
    check_tracks();
    need(disc_.lists.size() < 0x8000, "The disc has more than 32767 playback control lists");
    for (usize i = 0; i < disc_.lists.size(); ++i) {
        const ControlList& list = disc_.lists[i];
        const std::string where = "List " + std::to_string(i + 1);
        for (const Link* link : {&list.previous, &list.next, &list.back}) {
            check_link(*link, where);
        }
        std::visit([&](const auto& body) { check(body, where); }, list.body);
    }
    want(disc_.segments.empty() || !disc_.lists.empty(),
         "The disc has segment items but no playback control, so a player does not show them");
    return std::move(problems_);
}

}  // namespace

/// Runs the check.
std::vector<Problem> check_disc(const Disc& disc) {
    return DiscCheck(disc).run();
}

/// Looks for a problem of the level error.
bool has_errors(const std::vector<Problem>& problems) noexcept {
    return std::any_of(problems.begin(), problems.end(),
                       [](const Problem& problem) { return problem.level == Problem::Level::error; });
}

}  // namespace dc::vcd

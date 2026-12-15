// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/mastering/timeline.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <string>
#include <utility>

namespace dc::mastering {

namespace {

/// Gives an invalid_argument error.
Error bad(std::string message) {
    return fail(ErrorCode::invalid_argument, std::move(message));
}

/// Gives a not_found error for an identifier.
Error missing(std::string_view what, u64 id) {
    return fail(ErrorCode::not_found, std::string(what) + " " + std::to_string(id) + " does not exist.");
}

/// Sorts the lists of a state into their order.
void sort_state(TimelineState& s) {
    std::stable_sort(s.events.begin(), s.events.end(), [](const Event& a, const Event& b) {
        if (a.start != b.start) {
            return a.start < b.start;
        }
        return a.layer < b.layer;
    });
    std::stable_sort(s.tracks.begin(), s.tracks.end(),
                     [](const TrackMarker& a, const TrackMarker& b) { return a.position < b.position; });
    std::stable_sort(s.indexes.begin(), s.indexes.end(),
                     [](const IndexMarker& a, const IndexMarker& b) { return a.position < b.position; });
}

/// Moves the events that start at or after a sector, and the markers at or after it, by a distance.
/// The event with the identifier skip does not move.
void shift_from(TimelineState& s, s64 from, s64 delta, std::optional<u64> skip = std::nullopt) {
    for (auto& e : s.events) {
        if (e.start >= from && (!skip || e.id != *skip)) {
            e.start += delta;
        }
    }
    for (auto& t : s.tracks) {
        if (t.position >= from) {
            t.position += delta;
        }
    }
    for (auto& i : s.indexes) {
        if (i.position >= from) {
            i.position += delta;
        }
    }
}

/// Moves the markers in [from, to) by a distance, and gives them a mark so shift_from() can skip them.
void shift_markers_in(TimelineState& s, s64 from, s64 to, s64 delta, std::set<u64>& moved) {
    for (auto& t : s.tracks) {
        if (t.position >= from && t.position < to && moved.insert(t.id).second) {
            t.position += delta;
        }
    }
    for (auto& i : s.indexes) {
        if (i.position >= from && i.position < to && moved.insert(i.id).second) {
            i.position += delta;
        }
    }
}

/// Removes the markers in [from, to).
void remove_markers_in(TimelineState& s, s64 from, s64 to) {
    std::erase_if(s.tracks, [&](const TrackMarker& t) { return t.position >= from && t.position < to; });
    std::erase_if(s.indexes, [&](const IndexMarker& i) { return i.position >= from && i.position < to; });
}

/// Gives an event of a state, or null.
Event* event_in(TimelineState& s, u64 id) {
    for (auto& e : s.events) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

/// Gives the value of an envelope at an offset: linear between the points, constant outside them.
f64 envelope_at(const std::vector<EnvelopePoint>& points, f64 offset, f64 fallback) {
    if (points.empty()) {
        return fallback;
    }
    if (offset <= static_cast<f64>(points.front().offset)) {
        return points.front().value;
    }
    for (usize i = 1; i < points.size(); ++i) {
        const auto& a = points[i - 1];
        const auto& b = points[i];
        if (offset <= static_cast<f64>(b.offset)) {
            if (b.offset == a.offset) {
                return b.value;
            }
            const f64 t = (offset - static_cast<f64>(a.offset)) / static_cast<f64>(b.offset - a.offset);
            return a.value + (b.value - a.value) * t;
        }
    }
    return points.back().value;
}

/// Keeps the part [from, to) of an envelope, with offsets from `from`. It adds points at the two
/// ends when the cut falls between points, so that the values stay.
std::vector<EnvelopePoint> cut_envelope(const std::vector<EnvelopePoint>& points, s64 from, s64 to, f64 fallback) {
    if (points.empty()) {
        return {};
    }
    std::vector<EnvelopePoint> out;
    const auto f_from = static_cast<f64>(from);
    const auto f_to = static_cast<f64>(to);
    if (points.front().offset < from) {
        out.push_back({0, envelope_at(points, f_from, fallback)});
    }
    for (const auto& p : points) {
        if (p.offset >= from && p.offset <= to) {
            out.push_back({p.offset - from, p.value});
        }
    }
    if (points.back().offset > to) {
        out.push_back({to - from, envelope_at(points, f_to, fallback)});
    }
    return out;
}

/// Makes the fades fit in a length: it shortens the fade-out first, then the fade-in.
void fit_fades(Event& e) {
    e.fade_in.length = std::min(e.fade_in.length, e.length);
    e.fade_out.length = std::min(e.fade_out.length, e.length - e.fade_in.length);
}

/// Checks the points of an envelope.
Result<void> check_envelope(const std::vector<EnvelopePoint>& points, s64 length, f64 lo, f64 hi,
                            std::string_view what) {
    for (usize i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        if (p.offset < 0 || p.offset > length) {
            return bad(std::string(what) + " has a point outside the event.");
        }
        if (i > 0 && p.offset < points[i - 1].offset) {
            return bad(std::string(what) + " points are not in order.");
        }
        if (!(p.value >= lo && p.value <= hi)) {
            return bad(std::string(what) + " has a value outside its range.");
        }
    }
    return {};
}

/// Sorts the points of an envelope by offset.
void sort_points(std::vector<EnvelopePoint>& points) {
    std::stable_sort(points.begin(), points.end(),
                     [](const EnvelopePoint& a, const EnvelopePoint& b) { return a.offset < b.offset; });
}

}  // namespace

/// Evaluates the five fade curves.
f32 fade_shape_gain(FadeShape shape, f64 x) noexcept {
    x = std::clamp(x, 0.0, 1.0);
    f64 g = x;
    switch (shape) {
        case FadeShape::linear: g = x; break;
        case FadeShape::fast: g = 1.0 - (1.0 - x) * (1.0 - x) * (1.0 - x); break;
        case FadeShape::slow: g = x * x * x; break;
        case FadeShape::smooth: g = 0.5 - 0.5 * std::cos(std::numbers::pi * x); break;
        case FadeShape::sharp: {
            if (x < 0.5) {
                g = 4.0 * x * x * x;
            } else {
                const f64 y = 1.0 - x;
                g = 1.0 - 4.0 * y * y * y;
            }
            break;
        }
    }
    return static_cast<f32>(g);
}

/// Gives the menu name of a fade shape.
std::string_view fade_shape_name(FadeShape shape) noexcept {
    switch (shape) {
        case FadeShape::linear: return "Linear";
        case FadeShape::fast: return "Fast";
        case FadeShape::slow: return "Slow";
        case FadeShape::smooth: return "Smooth";
        case FadeShape::sharp: return "Sharp";
    }
    return "Linear";
}

/// Checks each list of the state and the overlaps on each layer.
Result<void> validate_timeline(const TimelineState& s) {
    std::set<u64> ids;
    /// Records an identifier and tells if it was new and in range.
    const auto take = [&](u64 id) { return id != 0 && id < s.next_id && ids.insert(id).second; };
    for (const auto& m : s.media) {
        if (!take(m.id)) {
            return bad("A media identifier is used twice or is out of range.");
        }
        if (m.samples <= 0) {
            return bad("The media file \"" + m.name + "\" has no audio.");
        }
        if (m.channels != 1 && m.channels != 2) {
            return bad("The media file \"" + m.name + "\" has " + std::to_string(m.channels) +
                       " channels. Use mono or stereo audio.");
        }
    }
    for (usize i = 0; i < s.events.size(); ++i) {
        const auto& e = s.events[i];
        if (!take(e.id)) {
            return bad("An event identifier is used twice or is out of range.");
        }
        if (std::none_of(s.media.begin(), s.media.end(), [&](const Media& m) { return m.id == e.media; })) {
            return bad("An event refers to a media file that does not exist.");
        }
        if (e.layer < 0 || e.layer >= timeline_layers) {
            return bad("An event is on a layer that does not exist.");
        }
        if (e.start < 0) {
            return bad("An event starts before the start of the timeline.");
        }
        if (e.length < 1) {
            return bad("An event has no length.");
        }
        if (e.offset < 0) {
            return bad("An event starts before the start of its media.");
        }
        if (!(e.gain_db >= silence_db && e.gain_db <= max_gain_db)) {
            return bad("An event gain is outside -inf to +6 dB.");
        }
        if (e.fade_in.length < 0 || e.fade_out.length < 0 || e.fade_in.length + e.fade_out.length > e.length) {
            return bad("The fades of an event are longer than the event.");
        }
        if (auto r = check_envelope(e.volume, e.length, silence_db, max_gain_db, "A volume envelope"); !r.ok()) {
            return r;
        }
        if (auto r = check_envelope(e.pan, e.length, -1.0, 1.0, "A pan envelope"); !r.ok()) {
            return r;
        }
        for (const auto& fx : e.effects) {
            if (fx.kind.empty()) {
                return bad("An event effect has no kind.");
            }
        }
        if (i > 0) {
            const auto& p = s.events[i - 1];
            if (p.start > e.start || (p.start == e.start && p.layer > e.layer)) {
                return bad("The events are not in order.");
            }
        }
    }
    // Two events on one layer must not overlap. The events are in start order, so compare each event
    // with the last end on its layer.
    std::vector<s64> layer_end(timeline_layers, 0);
    std::vector<bool> layer_used(timeline_layers, false);
    for (const auto& e : s.events) {
        const auto l = static_cast<usize>(e.layer);
        if (layer_used[l] && e.start < layer_end[l]) {
            return fail(ErrorCode::conflict, "Two events on layer " + std::to_string(e.layer + 1) + " overlap at " +
                                                 format_time(sector_to_samples(e.start), TimeFormat::cd_time) +
                                                 ". Put one of them on the other layer.");
        }
        layer_used[l] = true;
        layer_end[l] = std::max(layer_end[l], e.end());
    }
    for (usize i = 0; i < s.tracks.size(); ++i) {
        const auto& t = s.tracks[i];
        if (!take(t.id)) {
            return bad("A track marker identifier is used twice or is out of range.");
        }
        if (t.position < 0) {
            return bad("A track marker is before the start of the timeline.");
        }
        if (t.pause < 0) {
            return bad("A track has a negative pause.");
        }
        if (i > 0) {
            const auto& p = s.tracks[i - 1];
            if (t.position <= p.position) {
                return fail(ErrorCode::conflict, "Two track markers are at the same position.");
            }
            if (t.position - t.pause <= p.position) {
                return fail(ErrorCode::conflict, "The pause of track " + std::to_string(i + 1) +
                                                     " starts before the start of track " + std::to_string(i) + ".");
            }
        }
    }
    for (usize i = 0; i < s.indexes.size(); ++i) {
        const auto& x = s.indexes[i];
        if (!take(x.id)) {
            return bad("An index marker identifier is used twice or is out of range.");
        }
        if (x.position < 0) {
            return bad("An index marker is before the start of the timeline.");
        }
        if (i > 0 && x.position <= s.indexes[i - 1].position) {
            return fail(ErrorCode::conflict, "Two index markers are at the same position.");
        }
        if (std::any_of(s.tracks.begin(), s.tracks.end(),
                        [&](const TrackMarker& t) { return t.position == x.position; })) {
            return fail(ErrorCode::conflict, "An index marker is at the position of a track marker.");
        }
    }
    if (s.disc.cd_minutes < 1 || s.disc.cd_minutes > 99) {
        return bad("The disc length must be from 1 to 99 minutes.");
    }
    if (s.disc.default_pause < 0) {
        return bad("The default pause is negative.");
    }
    return {};
}

/// Checks the state and makes a timeline with an empty history.
Result<Timeline> Timeline::from_state(TimelineState state) {
    sort_state(state);
    if (auto r = validate_timeline(state); !r.ok()) {
        return r.error();
    }
    Timeline t;
    t.state_ = std::move(state);
    return t;
}

/// Finds a media file by identifier.
const Media* Timeline::find_media(u64 id) const noexcept {
    for (const auto& m : state_.media) {
        if (m.id == id) {
            return &m;
        }
    }
    return nullptr;
}

/// Finds an event by identifier.
const Event* Timeline::find_event(u64 id) const noexcept {
    for (const auto& e : state_.events) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

/// Finds a track marker by identifier.
const TrackMarker* Timeline::find_track(u64 id) const noexcept {
    for (const auto& t : state_.tracks) {
        if (t.id == id) {
            return &t;
        }
    }
    return nullptr;
}

/// Gives the largest event end.
s64 Timeline::end() const noexcept {
    s64 out = 0;
    for (const auto& e : state_.events) {
        out = std::max(out, e.end());
    }
    return out;
}

/// Gives the first track marker position.
s64 Timeline::disc_start() const noexcept {
    return state_.tracks.empty() ? 0 : state_.tracks.front().position;
}

/// Gives the length from the disc start to the end.
s64 Timeline::program_sectors() const noexcept {
    return std::max<s64>(0, end() - disc_start());
}

/// Gives the capacity of the target disc minus the program.
s64 Timeline::remaining_sectors() const noexcept {
    return static_cast<s64>(state_.disc.cd_minutes) * 60 * sectors_per_second - program_sectors();
}

/// Collects the snap points and gives the nearest one within the tolerance.
s64 Timeline::snap(s64 sector, s64 tolerance, std::optional<u64> ignore_event, const std::vector<s64>& extra) const {
    s64 best = sector;
    s64 best_distance = tolerance + 1;
    /// Takes a candidate when it is nearer than the best so far.
    const auto consider = [&](s64 p) {
        const s64 d = p > sector ? p - sector : sector - p;
        if (d <= tolerance && d < best_distance) {
            best = p;
            best_distance = d;
        }
    };
    for (const auto& e : state_.events) {
        if (ignore_event && e.id == *ignore_event) {
            continue;
        }
        consider(e.start);
        consider(e.end());
        if (e.fade_in.length > 0) {
            consider(e.start + e.fade_in.length);
        }
        if (e.fade_out.length > 0) {
            consider(e.end() - e.fade_out.length);
        }
    }
    for (const auto& t : state_.tracks) {
        consider(t.position);
        consider(t.position - t.pause);
    }
    for (const auto& i : state_.indexes) {
        consider(i.position);
    }
    for (const s64 p : extra) {
        consider(p);
    }
    return best;
}

/// Copies the state, runs the change, sorts and checks the copy, and commits it.
template <class F>
Result<void> Timeline::edit(std::string_view name, F&& change) {
    TimelineState next = state_;
    if (auto r = change(next); !r.ok()) {
        return r;
    }
    sort_state(next);
    if (auto r = validate_timeline(next); !r.ok()) {
        return r;
    }
    commit(name, std::move(next));
    return {};
}

/// Stores the new state. Outside a group it records the old state as an undo step.
void Timeline::commit(std::string_view name, TimelineState next) {
    if (next == state_) {
        return;
    }
    if (group_depth_ == 0) {
        undo_.push_back(Step{std::string(name), std::move(state_)});
        if (undo_.size() > history_limit) {
            undo_.erase(undo_.begin());
        }
        redo_.clear();
    }
    state_ = std::move(next);
    ++revision_;
}

/// Adds a media file with a new identifier.
Result<u64> Timeline::add_media(Media media) {
    u64 id = 0;
    auto r = edit("Add Media", [&](TimelineState& s) -> Result<void> {
        id = s.next_id++;
        media.id = id;
        s.media.push_back(std::move(media));
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return id;
}

/// Deletes the events of a media file, from the last to the first, and the media file.
Result<void> Timeline::remove_media(u64 id, bool ripple) {
    return edit("Remove Media", [&](TimelineState& s) -> Result<void> {
        if (std::erase_if(s.media, [&](const Media& m) { return m.id == id; }) == 0) {
            return missing("Media file", id);
        }
        std::vector<Event> doomed;
        for (const auto& e : s.events) {
            if (e.media == id) {
                doomed.push_back(e);
            }
        }
        std::sort(doomed.begin(), doomed.end(), [](const Event& a, const Event& b) { return a.start > b.start; });
        for (const auto& d : doomed) {
            std::erase_if(s.events, [&](const Event& e) { return e.id == d.id; });
            remove_markers_in(s, d.start, d.end());
            if (ripple) {
                shift_from(s, d.end(), -d.length);
            }
        }
        return {};
    });
}

/// Puts a whole media file after the last event, with a track marker when auto_tracks is on.
Result<u64> Timeline::append_media(u64 media) {
    u64 id = 0;
    auto r = edit("Insert Audio CD Track", [&](TimelineState& s) -> Result<void> {
        const auto it = std::find_if(s.media.begin(), s.media.end(), [&](const Media& m) { return m.id == media; });
        if (it == s.media.end()) {
            return missing("Media file", media);
        }
        s64 last_end = 0;
        for (const auto& e : s.events) {
            last_end = std::max(last_end, e.end());
        }
        Event e;
        e.id = id = s.next_id++;
        e.media = media;
        e.layer = 0;
        e.start = s.events.empty() ? 0 : last_end + s.disc.default_pause;
        e.length = std::max(sector_ceil(it->samples), min_track_sectors);
        if (s.disc.auto_tracks) {
            TrackMarker t;
            t.id = s.next_id++;
            t.position = e.start;
            t.pause = s.tracks.empty() ? 0 : s.disc.default_pause;
            t.data.title = it->name;
            s.tracks.push_back(std::move(t));
        }
        s.events.push_back(std::move(e));
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return id;
}

/// Adds an event with a new identifier, after a ripple shift when asked.
Result<u64> Timeline::insert_event(Event event, bool ripple) {
    u64 id = 0;
    auto r = edit("Insert Event", [&](TimelineState& s) -> Result<void> {
        if (event.length < 1) {
            return bad("An event needs a length of 1 sector or more.");
        }
        if (ripple) {
            shift_from(s, event.start, event.length);
        }
        event.id = id = s.next_id++;
        sort_points(event.volume);
        sort_points(event.pan);
        s.events.push_back(std::move(event));
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return id;
}

/// Removes an event, the markers inside it and, with ripple, the gap that it leaves.
Result<void> Timeline::delete_event(u64 id, bool ripple) {
    return edit("Delete Event", [&](TimelineState& s) -> Result<void> {
        const Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        const Event gone = *e;
        std::erase_if(s.events, [&](const Event& x) { return x.id == id; });
        remove_markers_in(s, gone.start, gone.end());
        if (ripple) {
            shift_from(s, gone.end(), -gone.length);
        }
        return {};
    });
}

/// Moves an event with the markers inside it, and with ripple the items after it.
Result<void> Timeline::move_event(u64 id, s64 start, s32 layer, bool ripple) {
    return edit("Move Event", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        const s64 delta = start - e->start;
        const s64 old_start = e->start;
        const s64 old_end = e->end();
        e->start = start;
        e->layer = layer;
        std::set<u64> moved;
        shift_markers_in(s, old_start, old_end, delta, moved);
        if (ripple && delta != 0) {
            for (auto& x : s.events) {
                if (x.id != id && x.start >= old_end) {
                    x.start += delta;
                }
            }
            for (auto& t : s.tracks) {
                if (t.position >= old_end && !moved.contains(t.id)) {
                    t.position += delta;
                }
            }
            for (auto& i : s.indexes) {
                if (i.position >= old_end && !moved.contains(i.id)) {
                    i.position += delta;
                }
            }
        }
        return {};
    });
}

/// Moves the start of an event and the media offset by the same amount.
Result<void> Timeline::trim_start(u64 id, s64 start) {
    return edit("Trim Event Start", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        const s64 end = e->end();
        if (start >= end) {
            return bad("The start of an event must be before its end.");
        }
        const s64 delta = start - e->start;
        const s64 offset = e->offset + sector_to_samples(delta);
        if (offset < 0) {
            return bad("The event cannot start before the start of its media.");
        }
        if (delta > 0) {
            e->volume = cut_envelope(e->volume, delta, e->length, 0.0);
            e->pan = cut_envelope(e->pan, delta, e->length, 0.0);
        } else {
            for (auto& p : e->volume) {
                p.offset -= delta;
            }
            for (auto& p : e->pan) {
                p.offset -= delta;
            }
        }
        e->offset = offset;
        e->start = start;
        e->length = end - start;
        fit_fades(*e);
        return {};
    });
}

/// Moves the end of an event, and with ripple the items after its old end.
Result<void> Timeline::trim_end(u64 id, s64 end, bool ripple) {
    return edit("Trim Event End", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        if (end <= e->start) {
            return bad("The end of an event must be after its start.");
        }
        const s64 old_end = e->end();
        e->length = end - e->start;
        e->volume = cut_envelope(e->volume, 0, std::min(e->length, old_end - e->start), 0.0);
        e->pan = cut_envelope(e->pan, 0, std::min(e->length, old_end - e->start), 0.0);
        fit_fades(*e);
        if (ripple) {
            shift_from(s, old_end, end - old_end, id);
        }
        return {};
    });
}

/// Cuts an event in two parts at a sector.
Result<u64> Timeline::split_event(u64 id, s64 at) {
    u64 second_id = 0;
    auto r = edit("Split Event", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        if (at <= e->start || at >= e->end()) {
            return bad("The split position must be inside the event.");
        }
        const s64 first_length = at - e->start;
        Event second = *e;
        second.id = second_id = s.next_id++;
        second.start = at;
        second.length = e->length - first_length;
        second.offset = e->offset + sector_to_samples(first_length);
        second.fade_in = Fade{};
        second.volume = cut_envelope(e->volume, first_length, e->length, 0.0);
        second.pan = cut_envelope(e->pan, first_length, e->length, 0.0);
        fit_fades(second);
        e->length = first_length;
        e->fade_out = Fade{};
        e->volume = cut_envelope(e->volume, 0, first_length, 0.0);
        e->pan = cut_envelope(e->pan, 0, first_length, 0.0);
        fit_fades(*e);
        s.events.push_back(std::move(second));
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return second_id;
}

/// Replaces the fades of an event.
Result<void> Timeline::set_fades(u64 id, Fade fade_in, Fade fade_out) {
    return edit("Event Fade Change", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        e->fade_in = fade_in;
        e->fade_out = fade_out;
        return {};
    });
}

/// Replaces the gain and the mute of an event.
Result<void> Timeline::set_gain(u64 id, f64 gain_db, bool mute) {
    return edit("Event Volume Change", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        e->gain_db = gain_db;
        e->mute = mute;
        return {};
    });
}

/// Replaces the volume envelope of an event.
Result<void> Timeline::set_volume_envelope(u64 id, std::vector<EnvelopePoint> points) {
    return edit("Volume Envelope Change", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        sort_points(points);
        e->volume = std::move(points);
        return {};
    });
}

/// Replaces the pan envelope of an event.
Result<void> Timeline::set_pan_envelope(u64 id, std::vector<EnvelopePoint> points) {
    return edit("Pan Envelope Change", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        sort_points(points);
        e->pan = std::move(points);
        return {};
    });
}

/// Replaces the effects of an event.
Result<void> Timeline::set_effects(u64 id, std::vector<EventEffect> effects) {
    return edit("Event FX Change", [&](TimelineState& s) -> Result<void> {
        Event* e = event_in(s, id);
        if (e == nullptr) {
            return missing("Event", id);
        }
        e->effects = std::move(effects);
        return {};
    });
}

/// Adds a track marker with a new identifier.
Result<u64> Timeline::add_track(s64 position, s64 pause, TrackData data) {
    u64 id = 0;
    auto r = edit("Insert Audio CD Track", [&](TimelineState& s) -> Result<void> {
        TrackMarker t;
        t.id = id = s.next_id++;
        t.position = position;
        t.pause = pause;
        t.data = std::move(data);
        s.tracks.push_back(std::move(t));
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return id;
}

/// Removes a track marker.
Result<void> Timeline::remove_track(u64 id) {
    return edit("Delete Audio CD Track", [&](TimelineState& s) -> Result<void> {
        if (std::erase_if(s.tracks, [&](const TrackMarker& t) { return t.id == id; }) == 0) {
            return missing("Track marker", id);
        }
        return {};
    });
}

/// Moves a track marker and sets its pause.
Result<void> Timeline::move_track(u64 id, s64 position, s64 pause) {
    return edit("Move Audio CD Track", [&](TimelineState& s) -> Result<void> {
        for (auto& t : s.tracks) {
            if (t.id == id) {
                t.position = position;
                t.pause = pause;
                return {};
            }
        }
        return missing("Track marker", id);
    });
}

/// Replaces the text and flags of a track.
Result<void> Timeline::set_track_data(u64 id, TrackData data) {
    return edit("Track Properties Change", [&](TimelineState& s) -> Result<void> {
        for (auto& t : s.tracks) {
            if (t.id == id) {
                t.data = std::move(data);
                return {};
            }
        }
        return missing("Track marker", id);
    });
}

/// Adds an index marker with a new identifier.
Result<u64> Timeline::add_index(s64 position) {
    u64 id = 0;
    auto r = edit("Insert Audio CD Index", [&](TimelineState& s) -> Result<void> {
        s.indexes.push_back(IndexMarker{id = s.next_id++, position});
        return {};
    });
    if (!r.ok()) {
        return r.error();
    }
    return id;
}

/// Removes an index marker.
Result<void> Timeline::remove_index(u64 id) {
    return edit("Delete Audio CD Index", [&](TimelineState& s) -> Result<void> {
        if (std::erase_if(s.indexes, [&](const IndexMarker& i) { return i.id == id; }) == 0) {
            return missing("Index marker", id);
        }
        return {};
    });
}

/// Moves an index marker.
Result<void> Timeline::move_index(u64 id, s64 position) {
    return edit("Move Audio CD Index", [&](TimelineState& s) -> Result<void> {
        for (auto& i : s.indexes) {
            if (i.id == id) {
                i.position = position;
                return {};
            }
        }
        return missing("Index marker", id);
    });
}

/// Replaces the disc data.
Result<void> Timeline::set_disc(DiscData disc) {
    return edit("Disc Properties Change", [&](TimelineState& s) -> Result<void> {
        s.disc = std::move(disc);
        return {};
    });
}

/// Replaces the whole state.
Result<void> Timeline::replace(TimelineState state, std::string name) {
    return edit(name, [&](TimelineState& s) -> Result<void> {
        s = std::move(state);
        return {};
    });
}

/// Opens a group of edits.
void Timeline::begin_group(std::string name) {
    if (group_depth_++ == 0) {
        group_name_ = std::move(name);
        group_before_ = state_;
    }
}

/// Closes a group of edits and records one step for the whole group.
void Timeline::end_group() {
    if (group_depth_ == 0) {
        return;
    }
    if (--group_depth_ > 0) {
        return;
    }
    if (group_before_ && !(*group_before_ == state_)) {
        undo_.push_back(Step{std::move(group_name_), std::move(*group_before_)});
        if (undo_.size() > history_limit) {
            undo_.erase(undo_.begin());
        }
        redo_.clear();
    }
    group_before_.reset();
    group_name_.clear();
}

/// Restores the state before the last step.
Result<void> Timeline::undo() {
    if (group_depth_ > 0) {
        return fail(ErrorCode::conflict, "Finish the current edit before you undo.");
    }
    if (undo_.empty()) {
        return fail(ErrorCode::conflict, "There is nothing to undo.");
    }
    Step step = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back(Step{step.name, std::move(state_)});
    state_ = std::move(step.state);
    ++revision_;
    return {};
}

/// Restores the state after the last undone step.
Result<void> Timeline::redo() {
    if (group_depth_ > 0) {
        return fail(ErrorCode::conflict, "Finish the current edit before you redo.");
    }
    if (redo_.empty()) {
        return fail(ErrorCode::conflict, "There is nothing to redo.");
    }
    Step step = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back(Step{step.name, std::move(state_)});
    state_ = std::move(step.state);
    ++revision_;
    return {};
}

/// Lists the undo names, the most recent first.
std::vector<std::string> Timeline::undo_names() const {
    std::vector<std::string> out;
    for (auto it = undo_.rbegin(); it != undo_.rend(); ++it) {
        out.push_back(it->name);
    }
    return out;
}

/// Lists the redo names, the next first.
std::vector<std::string> Timeline::redo_names() const {
    std::vector<std::string> out;
    for (auto it = redo_.rbegin(); it != redo_.rend(); ++it) {
        out.push_back(it->name);
    }
    return out;
}

/// Forgets all steps.
void Timeline::clear_history() noexcept {
    undo_.clear();
    redo_.clear();
}

}  // namespace dc::mastering

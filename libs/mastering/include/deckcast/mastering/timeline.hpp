// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disc timeline of a CD mastering project: media files, events (pieces of media on two layers),
/// CD track markers with pauses, index markers and the disc data. All positions on the timeline are
/// whole CD sectors (1/75 s). Each edit checks the result and keeps a named undo step. The timeline
/// holds no audio: the renderer (timeline_render.hpp) gets the audio of each media file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timecode.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::mastering {

/// The number of audio layers of the timeline. Events on different layers can overlap, which gives a crossfade.
inline constexpr s32 timeline_layers = 2;

/// The sectors of the default pause between two tracks (2 seconds).
inline constexpr s64 default_pause_sectors = 150;

/// The shortest track of a CD, in sectors (4 seconds).
inline constexpr s64 min_track_sectors = 300;

/// The highest gain of an event or a volume envelope, in dB.
inline constexpr f64 max_gain_db = 6.0;

/// The value of a volume envelope point that means silence (minus infinity dB).
inline constexpr f64 silence_db = -144.0;

/// The shape of a fade. The gain g of a fade-in at position x (0 to 1) is given. A fade-out uses the
/// mirror image: g(1 - x).
enum class FadeShape {
    linear,  ///< g = x.
    fast,    ///< g = 1 - (1 - x)^3: the level comes up quickly.
    slow,    ///< g = x^3: the level comes up late.
    smooth,  ///< g = 0.5 - 0.5 cos(πx): slow at both ends.
    sharp,   ///< A steep S-curve: g = 4x^3 below x = 0.5, 1 - 4(1 - x)^3 above.
};

/// Gives the gain of a fade-in of a shape at position x, from 0 (start) to 1 (end). x is clamped.
[[nodiscard]] f32 fade_shape_gain(FadeShape shape, f64 x) noexcept;

/// Gives the English name of a fade shape, for example "Smooth".
[[nodiscard]] std::string_view fade_shape_name(FadeShape shape) noexcept;

/// A fade at one end of an event.
struct Fade {
    FadeShape shape{FadeShape::linear};  ///< The curve.
    s64 length{0};                       ///< The length, in sectors. 0: no fade.

    /// Compares two fades.
    friend bool operator==(const Fade&, const Fade&) = default;
};

/// One point of an envelope.
struct EnvelopePoint {
    s64 offset{0};   ///< The position from the start of the event, in sectors. The points move with the event.
    f64 value{0.0};  ///< The value: dB for a volume envelope (silence_db to +6), -1 (left) to 1 (right) for pan.

    /// Compares two points.
    friend bool operator==(const EnvelopePoint&, const EnvelopePoint&) = default;
};

/// One effect of an event: an effect of dc_fx with its parameter values.
struct EventEffect {
    std::string kind;  ///< The effect: "filter", "echo", "reverb", "flanger", "phaser", "gate", "bitcrusher" or "eq3".
    std::vector<std::pair<std::string, f32>>
        params;          ///< Parameter identifiers and values. Others keep their initial value.
    bool bypass{false};  ///< True to switch the effect off without removing it.

    /// Compares two effects.
    friend bool operator==(const EventEffect&, const EventEffect&) = default;
};

/// A media file of the project. The timeline keeps its path and length, not its audio.
struct Media {
    u64 id{0};         ///< The identifier. add_media() sets it.
    std::string path;  ///< The file.
    std::string name;  ///< The name for people, for example the file name without the folder.
    s64 samples{0};    ///< The length at 44.1 kHz, in samples (frames).
    u16 channels{2};   ///< 1 or 2.

    /// Compares two media entries.
    friend bool operator==(const Media&, const Media&) = default;
};

/// An event: a piece of one media file at a position on a layer.
struct Event {
    u64 id{0};         ///< The identifier. The timeline sets it.
    u64 media{0};      ///< The media file.
    s32 layer{0};      ///< The layer: 0 or 1.
    s64 start{0};      ///< The first sector on the timeline.
    s64 length{0};     ///< The length, in sectors. 1 or more. Past the end of the media there is silence.
    s64 offset{0};     ///< The first sample of the media that plays at start.
    f64 gain_db{0.0};  ///< The gain of the event, silence_db to +6 dB.
    bool mute{false};  ///< True to silence the event.
    Fade fade_in;      ///< The fade at the start.
    Fade fade_out;     ///< The fade at the end.
    std::vector<EnvelopePoint> volume;  ///< The volume envelope, in dB, by offset. Empty: 0 dB.
    std::vector<EnvelopePoint> pan;     ///< The pan envelope, by offset. Empty: centre.
    std::vector<EventEffect> effects;   ///< The effects, in order.

    /// Gives the first sector after the event.
    [[nodiscard]] s64 end() const noexcept { return start + length; }

    /// Compares two events.
    friend bool operator==(const Event&, const Event&) = default;
};

/// The text and the subcode data of a CD track.
struct TrackData {
    std::string title;           ///< CD-Text title.
    std::string performer;       ///< CD-Text performer.
    std::string songwriter;      ///< CD-Text songwriter.
    std::string composer;        ///< CD-Text composer.
    std::string arranger;        ///< CD-Text arranger.
    std::string message;         ///< CD-Text message.
    std::string isrc;            ///< The ISRC: 12 characters (2 letters, 3 letters or digits, 7 digits), or empty.
    bool pre_emphasis{false};    ///< The audio has 50/15 µs pre-emphasis.
    bool copy_permitted{false};  ///< Set the "digital copy permitted" flag.

    /// Compares two track data entries.
    friend bool operator==(const TrackData&, const TrackData&) = default;
};

/// A CD track marker: the start of a track (index 1) and the pause (index 0) before it.
struct TrackMarker {
    u64 id{0};                         ///< The identifier. The timeline sets it.
    s64 position{0};                   ///< The sector of index 1.
    s64 pause{default_pause_sectors};  ///< The sectors of index 0 before the position. Not used for the first track.
    TrackData data;                    ///< The text and the flags.

    /// Compares two markers.
    friend bool operator==(const TrackMarker&, const TrackMarker&) = default;
};

/// A CD index marker (index 2 and up) inside a track.
struct IndexMarker {
    u64 id{0};        ///< The identifier. The timeline sets it.
    s64 position{0};  ///< The sector.

    /// Compares two markers.
    friend bool operator==(const IndexMarker&, const IndexMarker&) = default;
};

/// The data of the disc.
struct DiscData {
    std::string title;       ///< CD-Text album title.
    std::string performer;   ///< CD-Text album performer.
    std::string songwriter;  ///< CD-Text album songwriter.
    std::string composer;    ///< CD-Text album composer.
    std::string arranger;    ///< CD-Text album arranger.
    std::string message;     ///< CD-Text album message.
    std::string upc;         ///< The catalogue number (UPC/EAN, MCN): 13 digits, or empty.
    bool cd_text{true};      ///< Write CD-Text when any text is set.
    s32 cd_minutes{74};      ///< The length of the target disc: 74 or 80 minutes (any value from 1 to 99 is kept).
    s64 default_pause{default_pause_sectors};  ///< The pause before a new track, in sectors.
    bool auto_tracks{true};                    ///< append_media() adds a track marker at each new event.

    /// Compares two disc data entries.
    friend bool operator==(const DiscData&, const DiscData&) = default;
};

/// All the data of a timeline, without the undo history.
struct TimelineState {
    std::vector<Media> media;          ///< The media files, in the order they were added.
    std::vector<Event> events;         ///< The events, by start, then layer.
    std::vector<TrackMarker> tracks;   ///< The track markers, by position.
    std::vector<IndexMarker> indexes;  ///< The index markers, by position.
    DiscData disc;                     ///< The disc data.
    u64 next_id{1};                    ///< The next free identifier.

    /// Compares two states.
    friend bool operator==(const TimelineState&, const TimelineState&) = default;
};

/// Checks a state: identifiers, the order of the lists, layers, lengths, media references, the
/// envelope ranges and that two events on one layer do not overlap. It fails with invalid_argument
/// or conflict, with a message that names the problem. It does not check the Red Book rules of the
/// disc: see check_disc() in timeline_disc.hpp.
[[nodiscard]] Result<void> validate_timeline(const TimelineState& state);

/// The disc timeline of a project, with a named undo history. Each edit makes a copy of the data,
/// changes the copy, checks it with validate_timeline() and keeps it only when it is valid. Thus a
/// failed edit changes nothing. It is not thread-safe: use one thread, or a lock.
class Timeline {
public:
    /// The most undo steps that the history keeps.
    static constexpr usize history_limit = 500;

    /// Makes an empty timeline.
    Timeline() = default;

    /// Makes a timeline from a state, for example a loaded project. The history is empty. It fails
    /// when validate_timeline() fails.
    [[nodiscard]] static Result<Timeline> from_state(TimelineState state);

    /// Gives all the data.
    [[nodiscard]] const TimelineState& state() const noexcept { return state_; }

    /// Gives the media files.
    [[nodiscard]] const std::vector<Media>& media() const noexcept { return state_.media; }

    /// Gives the events, by start, then layer.
    [[nodiscard]] const std::vector<Event>& events() const noexcept { return state_.events; }

    /// Gives the track markers, by position.
    [[nodiscard]] const std::vector<TrackMarker>& tracks() const noexcept { return state_.tracks; }

    /// Gives the index markers, by position.
    [[nodiscard]] const std::vector<IndexMarker>& indexes() const noexcept { return state_.indexes; }

    /// Gives the disc data.
    [[nodiscard]] const DiscData& disc() const noexcept { return state_.disc; }

    /// Gives a media file, or null.
    [[nodiscard]] const Media* find_media(u64 id) const noexcept;

    /// Gives an event, or null.
    [[nodiscard]] const Event* find_event(u64 id) const noexcept;

    /// Gives a track marker, or null.
    [[nodiscard]] const TrackMarker* find_track(u64 id) const noexcept;

    /// Gives the first sector after the last event. 0 when there is no event.
    [[nodiscard]] s64 end() const noexcept;

    /// Gives the first sector of the disc: the position of the first track marker, or 0 when there is none.
    [[nodiscard]] s64 disc_start() const noexcept;

    /// Gives the sectors of the program on the disc: from disc_start() to end(). 0 when it is empty.
    [[nodiscard]] s64 program_sectors() const noexcept;

    /// Gives the sectors that are free on the target disc (cd_minutes): negative when the program is too
    /// long. This is the "Project Time Remaining" of the status bar.
    [[nodiscard]] s64 remaining_sectors() const noexcept;

    /// Gives the position nearest to a sector, within a tolerance, from the edges of the events, the
    /// fade ends, the markers and the cursor positions given. When nothing is that near, it gives the
    /// sector. ignore_event: an event to skip, for example the event that the user drags.
    [[nodiscard]] s64 snap(s64 sector, s64 tolerance, std::optional<u64> ignore_event = std::nullopt,
                           const std::vector<s64>& extra = {}) const;

    // Edits. Each edit records one undo step with the name in quotes, or none when it fails.

    /// Adds a media file ("Add Media") and gives its identifier. The length must be more than 0 and
    /// channels 1 or 2.
    [[nodiscard]] Result<u64> add_media(Media media);

    /// Removes a media file and its events ("Remove Media"). With ripple, the next events move back.
    [[nodiscard]] Result<void> remove_media(u64 id, bool ripple);

    /// Adds the whole media file as an event on layer 0 after the last event, with the default pause
    /// before it ("Insert Audio CD Track"). With auto_tracks, it adds a track marker at its start with
    /// the default pause; the title is the media name. Audio shorter than 4 s gets an event of 4 s:
    /// silence fills the rest. Gives the identifier of the event.
    [[nodiscard]] Result<u64> append_media(u64 media);

    /// Adds an event ("Insert Event"). With ripple, the events and markers at or after its start move
    /// later by its length. Gives its identifier. It fails with conflict when it overlaps an event on
    /// its layer.
    [[nodiscard]] Result<u64> insert_event(Event event, bool ripple);

    /// Deletes an event ("Delete Event"), and the track and index markers inside it. With ripple, the
    /// events and markers after it move back by its length.
    [[nodiscard]] Result<void> delete_event(u64 id, bool ripple);

    /// Moves an event to a sector and a layer ("Move Event"). The track and index markers inside the
    /// event move with it. With ripple, the events and markers after it move by the same distance.
    [[nodiscard]] Result<void> move_event(u64 id, s64 start, s32 layer, bool ripple);

    /// Moves the start of an event, and the media with it, so that the end stays ("Trim Event Start").
    /// The envelopes stay at the same place in the media. The new start must be before the end, and the
    /// media offset must stay 0 or more.
    [[nodiscard]] Result<void> trim_start(u64 id, s64 start);

    /// Moves the end of an event ("Trim Event End"). With ripple, the events and markers after the old
    /// end move by the change.
    [[nodiscard]] Result<void> trim_end(u64 id, s64 end, bool ripple);

    /// Splits an event in two at a sector inside it ("Split Event"). The first part keeps the fade-in
    /// and the identifier, the second part gets the fade-out. Gives the identifier of the second part.
    [[nodiscard]] Result<u64> split_event(u64 id, s64 at);

    /// Sets the fades of an event ("Event Fade Change"). The two fades together must fit in the event.
    [[nodiscard]] Result<void> set_fades(u64 id, Fade fade_in, Fade fade_out);

    /// Sets the gain and the mute of an event ("Event Volume Change").
    [[nodiscard]] Result<void> set_gain(u64 id, f64 gain_db, bool mute);

    /// Sets the volume envelope of an event ("Volume Envelope Change"). The points are sorted by offset.
    [[nodiscard]] Result<void> set_volume_envelope(u64 id, std::vector<EnvelopePoint> points);

    /// Sets the pan envelope of an event ("Pan Envelope Change"). The points are sorted by offset.
    [[nodiscard]] Result<void> set_pan_envelope(u64 id, std::vector<EnvelopePoint> points);

    /// Sets the effects of an event ("Event FX Change").
    [[nodiscard]] Result<void> set_effects(u64 id, std::vector<EventEffect> effects);

    /// Adds a track marker at a sector ("Insert Audio CD Track"). Gives its identifier. It fails with
    /// conflict when a track marker is at that sector.
    [[nodiscard]] Result<u64> add_track(s64 position, s64 pause, TrackData data = {});

    /// Removes a track marker ("Delete Audio CD Track").
    [[nodiscard]] Result<void> remove_track(u64 id);

    /// Moves a track marker and sets its pause ("Move Audio CD Track").
    [[nodiscard]] Result<void> move_track(u64 id, s64 position, s64 pause);

    /// Sets the text and the flags of a track ("Track Properties Change").
    [[nodiscard]] Result<void> set_track_data(u64 id, TrackData data);

    /// Adds an index marker at a sector ("Insert Audio CD Index"). Gives its identifier.
    [[nodiscard]] Result<u64> add_index(s64 position);

    /// Removes an index marker ("Delete Audio CD Index").
    [[nodiscard]] Result<void> remove_index(u64 id);

    /// Moves an index marker ("Move Audio CD Index").
    [[nodiscard]] Result<void> move_index(u64 id, s64 position);

    /// Sets the disc data ("Disc Properties Change").
    [[nodiscard]] Result<void> set_disc(DiscData disc);

    /// Replaces all the data ("name"), for example after an import. The state must be valid.
    [[nodiscard]] Result<void> replace(TimelineState state, std::string name);

    // Undo history.

    /// Starts a group: until the matching end_group(), all edits make one undo step with this name,
    /// for example for a drag with many moves. Groups can nest; the outer name is kept.
    void begin_group(std::string name);

    /// Ends a group. An empty group (no change) makes no step.
    void end_group();

    /// Tells if there is a step to undo.
    [[nodiscard]] bool can_undo() const noexcept { return !undo_.empty(); }

    /// Tells if there is a step to redo.
    [[nodiscard]] bool can_redo() const noexcept { return !redo_.empty(); }

    /// Undoes the last step. It fails with conflict when there is none, or inside a group.
    [[nodiscard]] Result<void> undo();

    /// Redoes the last undone step. It fails with conflict when there is none, or inside a group.
    [[nodiscard]] Result<void> redo();

    /// Gives the names of the undo steps, the next first. For the list next to the Undo button.
    [[nodiscard]] std::vector<std::string> undo_names() const;

    /// Gives the names of the redo steps, the next first.
    [[nodiscard]] std::vector<std::string> redo_names() const;

    /// Removes all undo and redo steps.
    void clear_history() noexcept;

    /// Gives a number that changes at each change of the data (edit, undo, redo), for caches and
    /// for the "modified" mark of the window.
    [[nodiscard]] u64 revision() const noexcept { return revision_; }

private:
    /// One undo or redo step.
    struct Step {
        std::string name;     ///< The name of the edit.
        TimelineState state;  ///< The state before the edit (undo) or after it (redo).
    };

    /// Runs an edit on a copy of the state, checks the copy, and keeps it with an undo step.
    template <class F>
    Result<void> edit(std::string_view name, F&& change);

    /// Keeps a new state and records the undo step.
    void commit(std::string_view name, TimelineState next);

    TimelineState state_;                        ///< The current data.
    std::vector<Step> undo_;                     ///< The undo steps, the oldest first.
    std::vector<Step> redo_;                     ///< The redo steps, the oldest first.
    u64 revision_{0};                            ///< The change counter.
    s32 group_depth_{0};                         ///< The nesting of begin_group().
    std::string group_name_;                     ///< The name of the outer group.
    std::optional<TimelineState> group_before_;  ///< The state at the start of the outer group.
};

}  // namespace dc::mastering

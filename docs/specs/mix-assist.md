# Mix assist specification: beat matching, cue points and loops in Air and Floor

Status: draft. The algorithms are implemented in `dc_analysis` (see [modules/analysis.md](../modules/analysis.md)). The integration in Air and Floor is planned. The variable-speed playback and the stem separation that the integration needs are not in core yet.

This document specifies how Air (broadcast and Auto DJ) and Floor (club DJ) use the beat matching, the suggested cue points and the suggested loops of core.

## 1 Scope

### 1.1 Goals

1. Synchronise the tempo and the beats of two decks with one control ("sync").
2. Keep two synchronised decks aligned while they play, also when a beat grid is a little wrong.
3. Suggest cue points when a track is analysed: start, mix in, sections, mix out, fade out and end.
4. Suggest loops without vocals, with a length in bars that the user sets.
5. Use the same algorithms in Air and Floor, so a track has the same suggestions in the two programs.

### 1.2 Not in scope

1. Tempo changes in a track. The beat grid has one tempo. Live recordings need more than one grid.
2. Time signatures other than 4 beats in a bar. `StructureOptions::beats_per_bar` can change, but the tests use 4 only.
3. Key lock (time stretch without a pitch change). A separate DSP component must supply it.

## 2 Data flow

1. The library scan calls `analyze_file` on a worker thread. The default options make the waveform, the tempo, the vocal activity, the structure, the cue suggestions and the loop suggestions in one pass.
2. The program writes the results to the library:
   - The beat grid as `BeatMarker` values. The first marker is on the downbeat (`TrackStructure::downbeat_grid()`), with `beat_in_bar` 1.
   - The suggested cues as `Cue` values, with the kinds in the table of section 4.3. The name is `cue_kind_name(kind)`.
   - The suggested loops as `Cue` values of kind `loop`, with `start_ms` and `end_ms`.
3. The suggestions do not replace cues that a user made or imported. The program keeps a suggestion only for an empty slot, and marks it as a suggestion (see section 6, item 1).
4. When a stem separator makes a vocal stem, the program calls `vocal_activity_from_stem` and then `suggest_loops` again. This result replaces the loop suggestions from the mix.

## 3 Beat matching

### 3.1 Sync

When the user pushes "sync" on a deck (the follower):

1. Get the leader. In Floor, it is the deck that the user set as the leader, or else the other deck that plays. In Air, it is the track that plays on air.
2. Call `match_tempo(leader_bpm, follower_bpm)`. The leader BPM is the grid BPM × the leader rate.
3. If `in_range` is false, do not change the rate. Show the message "Tempo out of range" on the deck. In Floor, the user can set a larger range (`max_pitch_percent`).
4. Set the follower rate to `rate`.
5. If the follower plays, call `align_phase` with `span_beats` 1 and seek by `seek_s`. If the follower does not play, align when it starts. With "bar sync" on, use the downbeat grids and `span_beats` 4.
6. Start a `PhaseLock` with `set_match(match)`.

### 3.2 Phase lock

On the audio thread, for each block:

1. Get the beat positions of the two decks at the start of the block: `grid.beat_at(position_s)`.
2. Call `PhaseLock::update`. Use the rate that it gives for the block.

Call `reset` after a load, a seek, a loop jump or a beat jump of a deck. The lock does not allocate, lock or throw.

When the user moves the pitch fader or the jog wheel of the follower, Floor turns off the lock until the user pushes "sync" again.

### 3.3 Variable speed

`Player` plays at the normal speed only. Sync needs a variable-speed (resampling) reader in `dc_audio`, and key lock needs a time stretch component. These are planned and are not part of this specification.

## 4 Cue points

### 4.1 Air

Air uses the cue points for automatic mixes:

| Cue | Use in Air |
| --- | --- |
| Start | The track starts here. Air skips the silence before it. |
| Fade out | When there is one, Air starts the next track here. |
| Mix out | For a track with a tempo, Air starts the next track here when the format allows a beat mix. |
| Mix in | For a beat mix, the next track starts here, synchronised as in section 3. |
| End | Air stops the track here. Without a fade out, Air starts the next track a short time before it (the station setting). |

The station can choose the mix point for each format: "fade out", "mix out" or "end".

### 4.2 Floor

Floor shows:

- The cues with a pad (`hot_cue` from 0 to 7) on the performance pads, with the standard pad colours (`ui::hot_cue_color(hot_cue + 1)`).
- The other cues as memory cues in the cue list and as marks on the waveform.
- Mix in and mix out as marks on the overview waveform, so the user sees where to start and end a mix.

### 4.3 Library kinds

| Suggested kind | `library::CueKind` |
| --- | --- |
| `start` | `load` |
| `mix_in` | `fade_in` |
| `mix_out`, `fade_out` | `fade_out` |
| Kinds with a pad | `hot`, with `slot` set to the pad |
| `end` and other kinds | `memory` |

## 5 Loops

### 5.1 Settings

The user sets these values in the preferences of Floor and Air. The program gives them to `LoopOptions`:

| Setting | Default | `LoopOptions` field |
| --- | --- | --- |
| Loop length in bars | 4 | `target_bars` |
| Allow shorter loops | On | `allow_shorter` |
| Loops with vocals | Avoid | `vocals` (`avoid` or `allow_removed`) |
| Most loops for each track | 8 | `max_loops` |

A change of a setting runs `suggest_loops` again from the stored structure. It does not decode the track again. The program must keep `TrackStructure` and `VocalActivity` with the analysis (or analyse the track again).

### 5.2 Vocals

1. Without stems, the vocal activity comes from `VocalAnalyzer`. Loops with vocals are not suggested.
2. With stems (a vocal stem from the stem separator), the vocal activity comes from `vocal_activity_from_stem`. With "Loops with vocals" set to "Remove vocals", loops with vocals are suggested with `needs_vocal_removal`. Floor plays such a loop without the vocal stem: the deck mutes the vocal stem from the loop start to the loop exit.
3. The stem separator is a separate component of core (`DC_WITH_STEMS`, ONNX Runtime). HT-Demucs v4 is the main model. UVR MDX-Net (2 stems) is the fallback.

### 5.3 Use

- Floor shows the suggested loops in the loop list. A loop with `needs_vocal_removal` has a "no vocals" mark.
- The auto loop button of Floor uses `beat_loop(grid, position, beats)`, with the beats from the loop length setting.
- Air can repeat an intro loop to make the intro longer for a talk-over, or repeat an outro loop to make a longer beat mix. Air uses only loops with the role `intro` or `outro`.

## 6 Open items

1. The library needs a flag that marks a cue as a suggestion, so the program can update suggestions without a change to the cues of the user.
2. The library needs storage for `VocalActivity` and `TrackStructure` (or the program analyses again when a loop setting changes).
3. Measure the suggestions on a set of real tracks with cue points that DJs made, and tune the thresholds.

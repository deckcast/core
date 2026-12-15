# dc_mastering

`dc_mastering` is layer 3 of core. It masters tracks and albums that are in memory, for example before Ripper writes a CD, or after Air or Floor records a set. It uses `dc_base`, `dc_dsp`, `dc_formats` and `dc_cd`. It also exports a mastered album as a DDP master for CD replication.

The chain runs offline. It allocates and goes through the audio more than once, so do not use it on the audio thread. Use a worker thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/mastering/mastering.hpp` | `EqBand`, `MasteringSettings`, `CdEncoding`, `HdcdCheck`, `MasteringReport`, `master_track`, `master_album` and `check_hdcd` |
| `deckcast/mastering/disc.hpp` | `DiscTrack`, `DiscInfo`, `DiscPlan`, `disc_layout`, `disc_audio_source` and `export_ddp` |
| `deckcast/mastering/timecode.hpp` | `TimeFormat`, `format_time`, `parse_time` and the sector rounding functions |
| `deckcast/mastering/timeline_render.hpp` | `MediaAudio`, `RenderPlan`, `Renderer`, `TimelinePlayer`, `check_clips` and `render_range` |
| `deckcast/mastering/timeline_disc.hpp` | `check_disc`, `make_disc`, `make_disc_output`, `make_disc_cue`, `export_timeline_ddp` and `export_timeline_wav_cue` |
| `deckcast/mastering/timeline_project.hpp` | `timeline_to_json`, `timeline_from_json`, the project file, and `timeline_from_cue` |
| `deckcast/mastering/timeline.hpp` | `Timeline`, `TimelineState`, `Media`, `Event`, `Fade`, `EnvelopePoint`, `EventEffect`, `TrackMarker`, `IndexMarker` and `DiscData` |

## The chain

The steps run in this order:

1. A 2nd-order high-pass filter against rumble (`high_pass_hz`, 30 Hz by default).
2. The EQ filters (`eq`): peaking, shelf and other biquad filters from `dc_dsp`. Set `eq_phase` to `linear` for linear-phase EQ (see below).
3. The three-band compressor (`multiband`), when it is set.
4. A gain to the loudness target (`target_lufs`, -14 LUFS by default), or the fixed `gain_db`.
5. The look-ahead limiter (`limiter`). The chain removes its delay, so the output has the same length and timing as the input.
6. Dither to `dither_bits` (16 by default) with `noise_shaping` (Lipshitz by default). Set `dither_bits` to none to keep float output. With `cd_encoding = CdEncoding::hdcd`, the chain makes HDCD in place of the dither (see below).

## HDCD output

Set `cd_encoding` to `CdEncoding::hdcd` to make an HDCD audio CD. The last step is then `dsp::HdcdEncoder` with the settings in `hdcd`, in place of the dither. The output is 16-bit audio, as with the dither. A player without a decoder plays it as a normal CD. A decoder gives about 20 bits of range. HDCD needs `dither_bits = 16` and 1 or 2 channels. Other settings fail with `invalid_argument`.

The chain then checks each track: `dsp::HdcdDecoder` decodes the 16-bit audio, and the chain compares the decoder output with the float master. `report.hdcd` (`HdcdCheck`) gives:

| Field | Meaning |
| --- | --- |
| `detected` | The decoder found HDCD in each track |
| `codes`, `peak_extend`, `max_gain_db` | The control codes, the use of peak extension and the largest gain step |
| `clipped` | Samples above the largest level that the codes give back. 0 for a correct master |
| `decoder_errors` | Codes that the decoder rejected. 0 for a correct master |
| `peak_error_db`, `rms_error_db` | The largest and the RMS difference of the decoder output from the master, in dBFS |
| `undecoded_lufs` | The loudness on a player without a decoder. It is higher than the target for a quiet master, because of the gain steps and the 6 dB of headroom of the decoder output |

For HDCD, `output_lufs` and `output_true_peak_db` are for the decoder output: the loudness target applies to the decoded master.

The difference is not 0. It has three sources: the 20-bit noise floor, the samples before the first code (about 47 frames) and the gain ramps, and the top of the peak extension curve, where one 16-bit step is about 200 steps of 20 bits. Typical values for music: RMS about -105 dBFS, peak about -75 dBFS with peak extension.

`check_hdcd(master, encoded)` makes the same check for audio that the chain did not make, for example a file that was encoded before.

"HDCD" is a trademark. See the open item in `docs/specs/hi-res-mastering.md`.

## Linear-phase EQ

With `eq_phase` set to `EqPhase::linear`, the chain applies the EQ bands as one linear-phase FIR filter with the same magnitude response as the biquads. The phase relations of the audio do not change, and the chain removes the delay of the filter, so the output keeps the timing of the input.

- The high-pass filter stays a biquad. It runs before the EQ.
- `linear_phase_taps` sets the length of the filter. 0 (the default) chooses it from the lowest band frequency with `dsp::linear_phase_taps_for`. An even value gets one more tap.
- A strong, narrow band causes pre-ringing before sharp transients. Use wide bands with linear-phase EQ.
- The chain designs the filter once for a track or an album. In the benchmark, a filter of 3841 taps (100 Hz at 48 kHz) takes about 1.3 ms for each second of stereo audio.

See "Linear-phase filters" in [dsp.md](dsp.md).

## Loudness and true peak

The limiter lowers the loudness of loud audio, so one gain from the input loudness does not reach the target. The chain does passes of the limiter:

1. It measures the integrated loudness of the output (ITU-R BS.1770, gated) and its true peak.
2. When the loudness is more than `tolerance_lu` (0.1 LU) from the target, it corrects the gain by the difference.
3. When the true peak is above `true_peak_ceiling_db` (-1 dBTP by default), it lowers the sample peak ceiling of the limiter by the excess and 0.05 dB.
4. It stops when both are correct, or after `max_passes` (6) passes. Then `MasteringReport::target_reached` is false. This occurs when the target is too loud for the ceiling.

The gain is at most +40 dB. Silence gets no gain.

## Albums

`master_album()` uses one gain for all tracks. It measures the loudness of the album over all tracks together. Thus a quiet song stays quieter than a loud song, as on the original album. All tracks must have the same sample rate and channel count. The limiter and the dither restart at each track.

## Report

`MasteringReport` gives:

- the loudness and the true peak of the input and of the output
- the gain before the limiter
- how much the limiter lowered the loudest sample peak (`peak_reduction_db`)
- the ceiling that the limiter used in the last pass, and the number of passes
- `target_reached`

## Progress and cancel

The progress function receives values from 0 to 1. Return false to cancel. The call then fails with `conflict`.

## Sample rate

The chain keeps the sample rate. For a CD, decode the audio at 44.1 kHz (`DecoderOptions::sample_rate` of `dc_media`), so that FFmpeg resamples it before mastering.

## Export to a CD master

`export_ddp(directory, tracks, info, options, progress)` writes the album as a DDP 2.00 fileset (see [cd.md](cd.md#ddp-filesets)), and the PQ sheet next to it as `PQSHEET.TXT` and `PQSHEET.CSV`. A replication plant reads the fileset. A CD writer can also write it with `cd::read_ddp()`, `cd::ddp_audio_source()` and `cd::write_disc()`.

```cpp
auto album = dc::mastering::master_album(tracks, settings);  // dither_bits = 16
dc::mastering::DiscInfo info;
info.title = "Album";
info.performer = "Artist";
info.upc = "0123456789012";
info.tracks = {{.title = "Intro"}, {.title = "Song", .pause_s = 0.0}};
auto report = dc::mastering::export_ddp("D:/Masters/Album", album.value(), info);
```

The tracks must be 44.1 kHz, mono or stereo. `DiscInfo` has one `DiscTrack` for each track: the CD-TEXT (title, performer, songwriter, composer), the ISRC, the pause before the track, more indexes, and the flags.

`disc_layout(tracks, info)` makes the disc:

1. The tracks are one stream. `pause_s` (2 s by default) is silence before a track. A pause of 0 makes the track follow the previous track sample by sample (gapless). The pause of track 1 is not used: the fileset adds the 2-second pregap of track 1.
2. Index 1 of a track is at the start of the sector (588 frames) that has its first frame. A track thus starts up to 13 ms early. Index 0 is at the start of the sector that has the first frame of the pause.
3. The stream ends with silence to a full sector.
4. The layout must obey the Red Book rules of `cd::validate_layout()`: for example 4 s or more for each track. Otherwise it fails with `invalid_argument`.

The DDP master identifier is `options.master_id`, else the UPC, else `DECKCAST`. CD-TEXT goes on the disc when `info.cd_text` is true and the disc has a text.

The conversion to 16 bits rounds each sample. When `master_album()` already dithered to 16 bits (`dither_bits = 16`, the default), the samples are on the 16-bit grid and the rounding changes nothing. For a float master, set `options.audio.dither` to dither with noise shaping. `report.clipped` counts the samples that were out of range. A mastered album has 0.

`disc_audio_source(tracks, plan)` gives the same 16-bit stream to `cd::write_disc()`, to write a CD-R directly. It keeps references to the tracks.

## Disc timeline

`Timeline` is the data of a CD mastering project (Dub milestone 6). It holds no audio. It holds these items:

- **Media.** The media files: the path, the name, the length in samples at 44.1 kHz and the channel count (1 or 2).
- **Events.** A piece of one media file at a position on layer 0 or layer 1. An event has a gain, a mute, a fade-in, a fade-out, a volume envelope, a pan envelope and a list of effects. Past the end of the media, an event is silent.
- **Track markers.** The start of a CD track (index 1) and its pause (index 0) before it. Each marker has the CD-Text fields, the ISRC, pre-emphasis and the copy flag.
- **Index markers.** Index 2 and up, inside a track.
- **Disc data.** The album CD-Text, the catalogue number (UPC/EAN), the target disc length (74 or 80 minutes), the default pause and "Automatically create tracks".

All positions are whole CD sectors (1/75 s). The media offset of an event is in samples.

### Rules

- Two events on the same layer must not overlap. Events on different layers can overlap. The renderer makes a crossfade there.
- The fade-in and the fade-out of an event must fit in the event.
- Volume envelope values are from `silence_db` (-144 dB, silence) to +6 dB. Pan values are from -1 (left) to 1 (right). Envelope offsets are from the start of the event, so the points move with the event.
- Two track markers must not be at the same position. The pause of a track must start after the start of the track before it.
- An index marker must not be at the position of a track marker.

`validate_timeline()` checks these rules. The Red Book rules of the disc (for example 4 s for each track) are not checked here, because an edit often goes through a state that breaks them.

### Edits

Each edit copies the data, changes the copy and checks it. When the check fails, the edit gives an error and the timeline does not change. When the check passes, the edit records an undo step with a name, for example "Insert Audio CD Track" or "Move Event".

| Edit | Ripple | Notes |
| --- | --- | --- |
| `append_media` | | The media goes after the last event, with the default pause. With "Automatically create tracks", a track marker goes at its start. Audio shorter than 4 s gets an event of 4 s. |
| `insert_event` | The items at or after its start move later by its length | |
| `delete_event` | The items after it move back by its length | The markers inside the event are deleted. |
| `move_event` | The items after it move by the same distance | The markers inside the event move with it. |
| `trim_start` | | The media moves with the start, so the audio stays at its timeline position. The envelopes stay on the media. |
| `trim_end` | The items after the old end move by the change | |
| `split_event` | | The first part keeps the fade-in, the second part keeps the fade-out. |

`snap()` gives the nearest edge of an event, the end of a fade, a marker or a pause start, within a tolerance.

### Undo history

`undo()` and `redo()` restore the data before and after a step. `undo_names()` and `redo_names()` give the names for the list next to the Undo and Redo buttons. `begin_group()` and `end_group()` make one step from many edits, for example for a drag. The history keeps 500 steps. `revision()` changes at each change of the data.

### Render and playback

`RenderPlan::make()` copies a timeline state and the audio of its media (`MediaAudio`: 44.1 kHz, mono or stereo, by media identifier) into an immutable plan. Make a new plan after each edit, on a worker thread. The plan adds the crossfades: when an event starts inside an event on the other layer and ends after it, the earlier event fades out and the later event fades in over the overlap. Each fade keeps its own shape, and a fade that is longer than the overlap stays. An event that is fully inside an event on the other layer is mixed on top without a crossfade.

`Renderer` mixes the plan into 44.1 kHz stereo float. For each sample of an event, the gain is the event gain, times the fade-in and fade-out curves, times the volume envelope (linear in dB between the points). The pan envelope is a balance control: a value above 0 lowers the left channel, a value below 0 lowers the right channel. Centre gives both channels at full level.

The effects of an event run after the gains, in order:

| Kind | Effect | Parameters |
| --- | --- | --- |
| `eq3` | A low shelf at 200 Hz, a peaking band at 1 kHz and a high shelf at 5 kHz | `low`, `mid`, `high`: -24 to +12 dB |
| `filter`, `echo`, `reverb`, `flanger`, `phaser`, `gate`, `bitcrusher` | The effects of `dc_fx` (see [fx.md](fx.md)) at 120 BPM | The parameter identifiers of the effect |

These effects replace the VST 2 plug-ins of the reference design. An effect keeps its state while the renderer plays on. A seek clears the state. The tail of an echo or a reverb stops at the end of its event. A bypassed effect is not in the plan. An unknown kind or parameter makes `RenderPlan::make()` fail with `invalid_argument`.

`TimelinePlayer` plays a plan with the shuttle of the reference design: the rate is from -2 to +2. 1 is normal play, 0 is stopped and a negative rate plays backwards. A rate other than 1 uses linear interpolation. Reverse play clears the effects for each block of 4096 frames. The renderer and the player do not allocate after they are made, so the audio thread can use them. The tests prove this with `AllocGuard`.

`check_clips()` renders the plan and finds the clips before an export: 3 samples in a row (`ClipCheckOptions::run`) at or above 16-bit full scale in one channel. It gives the first sample of each clip (up to 100), the count and the peak. `render_range()` renders a part of the plan into memory.

### Disc and export

`check_disc()` checks the Red Book rules of a timeline. It gives errors and warnings:

| Level | Problem |
| --- | --- |
| Error | No track marker, or more than 99 tracks |
| Error | A track shorter than 4 s, or no audio after the last track marker |
| Error | A bad ISRC form: 12 characters, the country (2 letters), the registrant (3 letters or digits), the year (2 digits) and the number (5 digits) |
| Error | A catalogue number that is not 13 digits |
| Error | More than 99 indexes in a track, an index marker in a pause, before the first track or after the end |
| Error | CD-Text that needs more than 256 packs |
| Warning | Audio before the first track marker. It is not on the disc |
| Warning | A catalogue number with a bad EAN-13 check digit |
| Warning | A program that is longer than the target disc (74 or 80 minutes) |

`make_disc()` makes the `cd::DiscLayout`. LBA 0 is the first track marker. Track n goes from its marker to the start of the pause of track n + 1. The last track ends at the end of the last event. The pause of the first track is not used, because the writer adds the 2-second pregap of track 1. The CD-Text is one English block (ISO 8859-1) with the album and track text, the catalogue number and the ISRCs.

`make_disc_output()` gives the 16-bit audio stream for `cd::write_disc()` and `cd::write_ddp()`. It dithers the float mix with noise shaping (Lipshitz by default), or rounds it. It counts the clipped samples. With `DiscOutputOptions::master`, the mastering chain runs over the whole program first: the program is rendered into memory (about 750 MB for 74 minutes) and `master_track()` makes the 16-bit output with dither or HDCD. Then the stream uses that output without more dither.

`export_timeline_ddp()` writes a DDP 2.00 fileset with the PQ sheets. `export_timeline_wav_cue()` writes one 16-bit WAV file and a CUE sheet (`make_disc_cue()`): CATALOG, the album text, and for each track the text, ISRC, FLAGS PRE and DCP, INDEX 00 for a pause and INDEX 01 and up. Before an export, `check_clips()` runs over the program. A clip stops the export with `conflict` and the message "Possible digital clipping in audio has been detected at time mm:ss:ff". Set `check_clips` to false to export anyway. With a mastering chain, the clip check does not run, because the limiter sets the peaks.

### Project file and CUE import

`timeline_to_json()` and `timeline_from_json()` write and read the project file: a JSON object with `"format": "deckcast-cd-project"`, a version, the media, the events, the markers and the disc data. The identifiers stay the same. A file from a newer version gives `unsupported`. `write_timeline_project()` writes a temporary file first, so a failure does not leave a part-written file. The paths of the media are stored as the program gives them.

`timeline_from_cue()` makes a timeline from a CUE sheet of audio tracks and one media entry for each FILE block. The files go one after the other on layer 0. Each track gets a track marker at INDEX 01, with the pause from INDEX 00 (also in the file before, as EAC writes it) and from PREGAP. A PREGAP is silence that is not in the file, so the event is cut there and the rest moves later. INDEX 02 and up become index markers. TITLE, PERFORMER, SONGWRITER, ISRC, CATALOG, FLAGS PRE and DCP, and REM COMPOSER are kept. A data track gives `unsupported`.

### Time formats

`format_time()` and `parse_time()` convert a position in samples to and from text:

| Format | Example |
| --- | --- |
| Audio CD time | `04:33:74` (minutes, seconds and sectors). With hours: `1:01:40:00` |
| SMPTE 24, 25, 29.97 non-drop, 29.97 drop frame and 30 fps | `00:59:56:12`, `01:00:00;00` (drop frame) |
| Samples | `1234567` |
| Seconds | `12.345` |
| Time | `01:01:01.250` |

SMPTE and CD time show the frame or the sector that has the position. `parse_time()` gives the first sample of that frame, so a position that goes through text and back stays in the same frame.

## Tests and benchmark

The tests use test music with drum-like peaks. They check these results:

- the loudness target, the true peak ceiling and the 16-bit grid
- a pass-through without a change
- linear-phase EQ: an impulse keeps its place with a symmetric response, the minimum-phase EQ does not, and both give +6 dB at the centre of a +6 dB band
- an album that keeps the difference between its tracks
- a target that cannot be reached
- the refusals, silence and a cancel
- HDCD output: the codes, the 16-bit grid, the decoder check against the float master, `check_hdcd()`, and the refusals
- the disc layout: pauses, gapless tracks, sector boundaries, indexes and CD-TEXT, and the layouts that a CD cannot hold
- the 16-bit stream: track positions, silence, mono tracks and repeatable dither
- a DDP export that `cd::read_ddp()` reads back with the same layout and audio, good checksums, the PQ sheets, the count of clipped samples and a cancel

`dc_mastering_bench` measures the whole chain with the three-band compressor on 10 s of stereo audio (`BM_MasterTrack`), the chain with HDCD output and its check (`BM_MasterTrackHdcd`), and `check_hdcd()` alone (`BM_CheckHdcd`).

The timeline tests check the append of media with pauses and track markers, the 4-second minimum, ripple delete, move and trim, split, overlaps on a layer, the refusal of bad values without a change, named undo and redo, groups, snap, and the five fade shapes. The time format tests check each format, drop-frame numbers and the return trip through text. `BM_TimelineRippleMove` measures one ripple edit on a disc of 99 tracks, and `BM_TimelineSnap` measures one snap on that disc.

The render tests check the place of events, the media offset, mono media, the mute, the fade shapes, the gain, the volume and pan envelopes, the crossfade between the layers, the effects and their checks, the same output from blocks and from one render, the shuttle (normal, double speed, reverse, stop, and no allocation) and the clip check. `BM_RenderTimeline` measures 1 s of a crossfade with fades and envelopes, without and with effects. `BM_PlayerVarispeed` measures one callback of 512 frames at 1.37 times. `BM_CheckClips` measures the clip check of 35 s.

The disc tests check the ISRC and catalogue number forms, the layout from the markers, the errors and warnings of `check_disc()`, a DDP export that `cd::read_ddp()` reads back with the same layout, audio and checksums, the WAV and CUE export, the stop at a clip, and the mastering chain in the export. The project tests check the return trip through JSON and the file, the refusals, and the import of a CUE sheet with one file (INDEX 00, INDEX 02 and PREGAP) and of an EAC sheet with one file for each track. `BM_DiscSource` measures 10 s of the dithered 16-bit stream, and `BM_ProjectJson` measures the save and the load of a project of 20 tracks.

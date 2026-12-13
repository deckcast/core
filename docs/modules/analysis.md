# dc_analysis

`dc_analysis` is layer 3 of core. It analyses tracks for the library, the players and the taggers. It uses `dc_base`, `dc_dsp` and `dc_formats`. When the build has `dc_media` (FFmpeg), it also decodes files.

It finds loudness, ReplayGain, waveform data, tempo, the beat grid, the key and the vocal activity. From these results, it finds the structure of a track and suggests cue points and loops. It also has the beat matching functions that Air and Floor use to synchronise two decks.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/analysis/replaygain.hpp` | `ReplayGain`, `track_replaygain`, `album_replaygain` and the tag text functions |
| `deckcast/analysis/waveform.hpp` | `WaveformBuilder`, `Waveform`, `overview` and the compact waveform format |
| `deckcast/analysis/tempo.hpp` | `TempoAnalyzer`, `BeatGrid` and `fit_grid` |
| `deckcast/analysis/key.hpp` | `Key`, key names (standard, Camelot, Open Key), `parse_key` and the rules of harmonic mixing |
| `deckcast/analysis/key_detection.hpp` | `KeyAnalyzer` and `key_of_chroma` |
| `deckcast/analysis/vocals.hpp` | `VocalAnalyzer`, `VocalActivity`, `vocal_level` and `vocal_activity_from_stem` |
| `deckcast/analysis/structure.hpp` | `analyze_structure`, `TrackStructure`, `Section` and `beat_features` |
| `deckcast/analysis/cue_points.hpp` | `suggest_cues`, `SuggestedCue` and `SuggestedCueKind` |
| `deckcast/analysis/loop_points.hpp` | `suggest_loops`, `SuggestedLoop`, `LoopOptions` and `VocalPolicy` |
| `deckcast/analysis/beat_match.hpp` | `match_tempo`, `align_phase`, `bar_grid`, `beat_loop` and `PhaseLock` |
| `deckcast/analysis/track.hpp` | `TrackAnalyzer`, `analyze`, `analyze_file` and `analyze_album` |
| `deckcast/analysis/fingerprint.hpp` | `fingerprint_audio`, `fingerprint_file`, `AudioFingerprint`, `has_fingerprints` and `acoustid_text`: acoustic fingerprints with Chromaprint. See [Fingerprints](#fingerprints) |

## Track analysis

`TrackAnalyzer` makes all results in one pass through the audio. Give it blocks of interleaved audio with `add`, then call `finish`. The result (`TrackAnalysis`) has:

- The loudness: integrated loudness, loudness range, sample peak and true peak.
- The ReplayGain track gain and peak.
- The waveform data.
- The tempo, the beats and the beat grid.
- The key.
- The vocal activity.
- The structure: the downbeat and the sections.
- The suggested cue points and loops.

`TrackAnalysisOptions` turns off the parts that are not necessary. The true peak takes approximately 40 % of the analysis time.

A 1-channel track is measured as dual mono by default (`mono_as_dual_mono`), because the players send mono audio to two speakers. Thus a mono track and the same track in stereo get the same gain.

Three functions do the complete work:

- `analyze(audio)` analyses a `formats::PcmAudio` in memory.
- `analyze_file(path)` decodes a file with `dc_media` and analyses it. The audio is not kept in memory.
- `analyze_album(paths)` analyses each file and calculates the album gain.

Without `dc_media` (`DC_WITH_FFMPEG=OFF`), `analyze_file` and `analyze_album` fail with `unsupported`.

The analysis is not real-time safe. Run it on a worker thread, for example a `dc::ThreadPool`. Each call to `add` sets the thread to flush denormals to zero for the call.

## ReplayGain

The functions follow ReplayGain 2.0. The reference level is -18 LUFS (`replaygain_reference_lufs`). The gain is the reference level minus the integrated loudness.

- The track peak is the true peak when the analysis measures it, otherwise the sample peak. The value can be above 1.0.
- The album gain comes from the loudness of all tracks together, not from the mean of the track gains. The album peak is the largest track peak.
- Silence has no gain: the functions give no value.

`format_replaygain_gain` gives text such as `-6.52 dB` or `+1.30 dB`. `format_replaygain_peak` gives text with six decimals, such as `0.988525`. The text does not depend on the locale. The `dc_tags` fields `replay_gain_track_gain` and `replay_gain_track_peak` take the numbers directly.

## Waveform data

`WaveformBuilder` divides the audio into bins of equal length. The default is 100 bins each second (10 ms). It mixes all channels to mono, then keeps these values for each bin:

| Value | Meaning |
| --- | --- |
| `min`, `max` | The lowest and the highest sample value |
| `rms` | The root mean square level |
| `low` | The peak below 250 Hz |
| `mid` | The peak from 250 Hz to 2.5 kHz |
| `high` | The peak above 2.5 kHz |

The three bands come from Linkwitz-Riley crossovers (two Butterworth biquads in series). A display can colour each bin from the three band values. `WaveformOptions` sets the bin rate and the crossover frequencies.

`overview(waveform, bins)` gives fewer bins, for example one for each pixel of an overview display. For each group of bins, `min` and `max` are the extremes, `rms` is the RMS of the group, and the bands are the largest values.

### Waveform format

`encode_waveform` writes the data in the DeckCast waveform format, version 1. Keep it in the library database or in a file. A track of 5 minutes at 100 bins each second needs 180 kB. `decode_waveform` reads it, and fails with `parse` for data that is not complete or not in the format.

All numbers are little-endian.

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 4 | The text `DCWF` |
| 4 | 1 | Version: 1 |
| 5 | 1 | Bytes for each bin: 6 |
| 6 | 2 | Reserved: 0 |
| 8 | 4 | Sample rate, an unsigned integer |
| 12 | 8 | Frames for each bin, an IEEE 754 double |
| 20 | 8 | Frame count of the audio, an unsigned integer |
| 28 | 4 | Bin count, an unsigned integer |
| 32 | 6 × bin count | The bins |

Each bin has 6 bytes:

| Byte | Value |
| --- | --- |
| 0 | `min`, a signed byte: the value × 127 |
| 1 | `max`, a signed byte: the value × 127 |
| 2 | `rms`, an unsigned byte: the value × 255 |
| 3 | `low`, an unsigned byte: the value × 255 |
| 4 | `mid`, an unsigned byte: the value × 255 |
| 5 | `high`, an unsigned byte: the value × 255 |

Values outside full scale are clamped. A change to the layout needs a new version number.

## Tempo and beat grid

`TempoAnalyzer` finds the tempo in four steps:

1. **Onset envelope.** It mixes the audio to mono and calculates 100 spectra each second. The onset value of each spectrum is the sum of the increases of the log-compressed magnitudes (spectral flux). It keeps two envelopes: all frequencies, and the band below 200 Hz. The low band follows the kick drum. Without it, loud hi-hats and snares between the beats can move the result to one and a half beats.
2. **Tempo.** The autocorrelation of the envelope gives the beat period. A mild preference for 120 BPM (Ellis 2007) chooses between periods that score the same. A parabola through three values gives a period between frames. The result is then moved into the BPM range: a tempo below the range is doubled, and a tempo above it is halved.
3. **Beats.** Dynamic programming finds the beats (Ellis 2007, "Beat tracking by dynamic programming"). Each beat adds its onset value, and a gap that is not one period costs a penalty.
4. **Grid.** `fit_grid` fits a constant tempo to the beats with linear regression. Each beat gets its index from the gap to the previous beat, so a missing beat does not change the result. When the tempo is less than 0.05 BPM from a whole number, the grid uses the whole number (`snap_to_whole`).

The default BPM range is 87.5 to 175 BPM: exactly one octave, so each tempo has one result. Set `TempoOptions::min_bpm` and `max_bpm` for the genre. The highest tempo must be at least two times the lowest.

`BeatGrid` has the tempo and the time of the first beat at or after the start. `beat_time_s(n)`, `beat_at(t)` and `nearest_beat_s(t)` convert between beats and times. The grid has one tempo for the whole track. Tracks with a changing tempo, for example live recordings, need more than one grid; core does not make them yet.

The analysis needs at least 4 seconds of audio. Audio without onsets, for example silence or one long tone, gives no tempo. `confidence` (0 to 1) is the autocorrelation at the tempo, divided by the autocorrelation at lag 0.

## Key

`KeyAnalyzer` finds the key from a chromagram: the energy of each of the 12 pitch classes over the whole track.

1. It mixes the audio to mono and calculates spectra of about 0.18 s (about 5.5 Hz for each bin), with half-frame hops.
2. It adds the magnitude of each bin from 82 Hz (E2) to 2093 Hz (C7) to the pitch class of the nearest note. The weight is 1 at the centre of a note and falls to 0 between two notes. `KeyOptions::tuning_hz` sets the frequency of A4 (default 440 Hz).
3. It scales each spectrum so that its largest pitch class is 1, so quiet parts count as much as loud parts.
4. It gives the key whose profile has the best Pearson correlation with the chromagram. The profiles are the major and minor key profiles of Krumhansl and Kessler (1982).

`KeyEstimate` has the key, the correlation of all 24 keys, and a confidence: how much better the best key is than the second best (0 to 1). Relative keys (for example C major and A minor) have the same notes, so their scores are often near each other.

### Key names

`key_name(key, notation)` gives the name of a key:

| Notation | C major | A minor | F sharp minor |
| --- | --- | --- | --- |
| `standard` | C | Am | F#m |
| `camelot` | 8B | 8A | 11A |
| `open_key` | 1d | 1m | 4m |

The standard names use the spelling of DJ software: Db, Eb, F#, Ab and Bb for major keys, and C#m, Ebm, F#m, G#m and Bbm for minor keys.

`parse_key(text)` reads all three notations and the common spellings, for example "A minor", "a min", "Dbm", "D#m", "Bbmaj", "F♯m", "8A" and "1m". Case and spaces are ignored, except that "m" alone means minor and "M" alone means major. Use it to read the key tag of a file (`dc::tags::Tags::key`).

### Harmonic mixing

`key_relation(from, to)` gives how two keys relate on the Camelot wheel: the same key, one step up (the dominant), one step down (the subdominant), the relative key, or other. `harmonic_match(a, b)` is true for all relations except other.

`transpose(key, semitones)` moves a key. `key_at_speed(key, ratio)` gives the key of a track that plays faster or slower without key lock: +6 % is about one semitone up.

## Speed

`BM_TrackAnalysis` analyses 10 s of stereo audio at 44.1 kHz. On the benchmark computer (release build):

| Options | Time for 10 s of audio |
| --- | --- |
| All parts, with true peak | 116 ms |
| Loudness without true peak | 12 ms |
| Waveform only | 27 ms |
| Tempo only | 11 ms |
| Key only | 3 ms |

Thus a track of 5 minutes takes approximately 3.5 s with all parts, without the decoding time.

`BM_TrackAnalysis/5` measures the vocal analysis only. `suggestions_bench.cpp` measures the structure, the cue and loop suggestions (for a track of 5 minutes), the vocal analysis (10 s of audio) and one `PhaseLock::update`. On a cloud computer (release build, not the benchmark computer):

| Benchmark | Time |
| --- | --- |
| Vocals only, 10 s of audio (`BM_TrackAnalysis/5`) | 2 ms |
| `BM_AnalyzeStructure`, 5 minutes | 0.08 ms |
| `BM_SuggestCues`, 5 minutes | 0.4 ms |
| `BM_SuggestLoops`, 5 minutes | 0.06 ms |
| `BM_PhaseLockUpdate` | 5 ns |

The structure and the suggestions use the waveform data and the beat grid. They do not decode the audio again, so they add almost no time to the analysis.

## Vocal activity

`VocalActivity` tells how much singing or rapping there is at each time of a track. The values are from 0 (no vocals) to 1 (vocals), at a fixed rate (`values_per_second`). The loop suggestions use it to find loops without vocals. The cue suggestions use it to find where the vocals start.

The curve comes from one of two sources:

| Source | Function | Result |
| --- | --- | --- |
| The mix | `VocalAnalyzer` | Finds vocals with a pitch tracker. No stems are necessary. |
| A vocal stem | `vocal_activity_from_stem` | Measures the level of the vocal stem from a stem separator. This result is more accurate. |

`VocalAnalyzer` uses frames of about 85 ms, with a new frame each 21 ms. It does these steps:

1. It removes the held sounds. Each frequency bin keeps only the part of its magnitude above the lowest magnitude of the bin in the last 0.5 s. Thus a pad or a long synth note goes away. A voice moves its pitch, so most of it stays.
2. It finds the strongest pitch from 100 to 900 Hz with a harmonic sum (10 harmonics up to 4 kHz). It also calculates how much this pitch stands out from the other pitches (the harmonicity). Drums and noise have no clear pitch.
3. In a window of about 0.4 s, most frames must have a pitch near the pitch of the frame before. Drum hits and noise have a pitch that jumps.
4. It measures the median pitch change in the window. A voice has vibrato and slides. A bass note or a held note does not move.
5. It smooths the result with a moving mean of 0.3 s.

A lead instrument that bends its notes, for example a saxophone or a guitar with vibrato, can also get a high value. Do not use the analyser as a speech detector.

`vocal_activity_from_stem` gives 50 values each second. An RMS level of -45 dBFS or less gives 0. An RMS level of -30 dBFS or more gives 1.

`vocal_level(activity, from, to)` gives the 90th percentile of the values in a time range. Thus one short sound does not count, but a sung phrase does.

## Structure

`analyze_structure(waveform, grid)` finds the bars and the sections of a track. It uses the waveform data and the beat grid of the analysis.

1. **Beat features.** `beat_features` gives the mean RMS, low, mid and high levels of each beat. The structure scales each level by its 95th percentile, so the loud parts of the track are about 1.
2. **Downbeat.** For each beat position in the bar, the analysis adds the squared change of the levels from the previous beat. Sections start on bar lines, so the downbeat is the position with the largest sum. `downbeat_confidence` is low for a track without changes of sound. `downbeat_grid()` gives the grid with beat 0 on a downbeat.
3. **Sections.** At each bar line, the analysis compares the mean levels of the 2 bars before the line with the 2 bars after it (`window_bars`). A peak of this change that is more than `threshold` (0.12) starts a section. Sections are at least 4 bars long (`min_section_bars`).

Each `Section` has its first beat, its times, its mean energy and low level (0 to about 1), and the change at its start.

The analysis supposes 4 beats in each bar (`beats_per_bar`) and one tempo for the track.

## Suggested cue points

`suggest_cues(waveform, structure, vocals)` gives cue points in time order. `structure` and `vocals` can be null.

| Kind | Name | Position | Needs |
| --- | --- | --- | --- |
| `start` | Start | The first time with an RMS level above -48 dBFS (`start_dbfs`) | Waveform |
| `mix_in` | Mix in | The first bar line at or after the start. Pad 0. | Structure |
| `intro_end` | Intro end | The first section, after a quieter intro | Structure |
| `vocal_in` | Vocals | The bar line nearest to the start of the vocals (activity above 0.5 for 2 s) | Structure and vocals |
| `breakdown` | Breakdown | A section where the low level falls to less than half | Structure |
| `drop` | Drop | A section where the low level comes back (more than two times) | Structure |
| `section` | Section | Another section | Structure |
| `outro` | Outro | The last section, when it starts after 60 % of the track and is quieter | Structure |
| `mix_out` | Mix out | The outro, or 16 bars (`mix_out_bars`) before the last bar line of the beats | Structure |
| `fade_out` | Fade out | The level stays 10 dB (`fade_drop_db`) below the median level until the end, in the last 30 % of the track | Waveform |
| `end` | End | The last time with an RMS level above -48 dBFS (`end_dbfs`) | Waveform |

The section cues get pads 1 to 7 (`hot_cues` is 8). When there are more section cues than pads, the cues with the largest change get pads. The other cues stay memory cues (`hot_cue` is -1). `cue_kind_name` gives the English name, for the cue name in the library.

To keep a suggestion in the library, use these `library::CueKind` values:

| Suggested kind | Library kind |
| --- | --- |
| `start` | `load` |
| `mix_in` | `fade_in` |
| `mix_out`, `fade_out` | `fade_out` |
| Kinds with a pad | `hot`, with `slot` set to the pad |
| Other kinds | `memory` |

## Suggested loops

`suggest_loops(structure, vocals, options)` gives loops in time order. Each loop starts on a bar line and has a length in bars.

1. A candidate starts on each bar line, with the target length (`target_bars`, default 4). With `allow_shorter`, the candidates also have half the target, a quarter of the target and so on, down to `min_bars`.
2. A candidate that crosses the start of a section is not used. A candidate with a mean RMS level below 0.1 of the loud level is not used.
3. The score compares each beat of the loop with the beat one loop length later. At the end of a section, it compares with the beat one loop length before. The score is 1 for a part that repeats exactly and 0 for a mean distance of 0.5. A length that is not the target loses 10 % of the score for each halving.
4. With vocal data, a candidate with a vocal level above `max_vocal` (0.3) has vocals. With `VocalPolicy::avoid` (the default), it is not used. With `VocalPolicy::allow_removed`, it is used with `needs_vocal_removal` set and 10 % less score. The player must then play the loop without the vocal stem.
5. The result has the best loop of the intro and the best loop of the outro first, then the best other loops. The loops do not overlap. The result has at most `max_loops` (8) loops with a score of at least `min_score` (0.6).

Without vocal data (a null pointer), the loops are not checked for vocals. `TrackAnalyzer` gives vocal data by default.

`role` tells if a loop is in the intro, the body or the outro. Intro and outro loops are good for mixes.

## Beat matching

`beat_match.hpp` synchronises the tempo and the phase of one deck (the follower) with another deck (the leader). These functions do not use the audio. They use the beat grids and the play positions.

| Function | Result |
| --- | --- |
| `match_tempo(leader_bpm, follower_bpm)` | The play rate of the follower. It also tries half and double tempo (`beat_ratio` 0.5 or 2), and uses the ratio with the smallest rate change. `in_range` is false when the change is more than 8 % (`max_pitch_percent`). |
| `align_phase(leader, t, follower, t, ratio, span)` | The phase error, in leader beats, and the seek that removes it. `span` 1 aligns beats, 4 aligns bars and 16 aligns phrases of 4 bars. The seek is the shortest move, so it is never more than half a span. For bars, give grids that start on a downbeat. |
| `bar_grid(grid, downbeat)` | A grid with beat 0 on a downbeat. |
| `beat_loop(grid, t, beats)` | A loop of a number of beats that starts on the beat nearest to a time, for an "auto loop" button. |

`PhaseLock` keeps the beats aligned while two decks play. Call `update` once for each audio block with the beat positions of the two decks. It gives the rate of the follower: the base rate from `match_tempo`, with a small correction ("nudge"). The correction has two parts:

- A proportional part removes most of a phase error in `response_s` (2 s).
- An integral part learns a constant tempo error, for example when the beat grid is 0.2 BPM wrong (`drift_gain`).

The correction is never more than `max_nudge` (2 %). A phase error below `deadband_s` (0.5 ms) gets no new correction. `update` does not allocate, lock or throw, so it is real-time safe. Call `reset` after a load or a seek.

## Fingerprints

`fingerprint_audio(audio)` and `fingerprint_file(path)` make the acoustic fingerprint of a song with Chromaprint, in the default algorithm of Chromaprint, which AcoustID also uses. The fingerprint has one 32-bit item for each 124 ms of sound. Two encodings of the same recording (for example a FLAC file and an MP3 file) give items that are almost the same; a different recording gives different items. `dc_library` compares and searches the fingerprints (`compare_fingerprints`, `Library::fingerprint_candidates`).

`fingerprint_file()` decodes the file at 11,025 Hz mono, which is the rate that Chromaprint uses. It reads only the first `FingerprintOptions::max_seconds` (120 s). `acoustid_text()` gives the compressed text form that the AcoustID web service and its database use.

The build option `DC_WITH_CHROMAPRINT` (ON) adds Chromaprint. Without it, `has_fingerprints()` is false and the functions give `unsupported`. Chromaprint has the LGPL-2.1 licence; see [licensing.md](../licensing.md).

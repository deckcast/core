# dc_analysis

`dc_analysis` is layer 3 of core. It analyses tracks for the library, the players and the taggers. It uses `dc_base`, `dc_dsp` and `dc_formats`. When the build has `dc_media` (FFmpeg), it also decodes files.

It finds loudness, ReplayGain, waveform data, tempo, the beat grid and the key.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/analysis/replaygain.hpp` | `ReplayGain`, `track_replaygain`, `album_replaygain` and the tag text functions |
| `deckcast/analysis/waveform.hpp` | `WaveformBuilder`, `Waveform`, `overview` and the compact waveform format |
| `deckcast/analysis/tempo.hpp` | `TempoAnalyzer`, `BeatGrid` and `fit_grid` |
| `deckcast/analysis/key.hpp` | `Key`, key names (standard, Camelot, Open Key), `parse_key` and the rules of harmonic mixing |
| `deckcast/analysis/key_detection.hpp` | `KeyAnalyzer` and `key_of_chroma` |
| `deckcast/analysis/track.hpp` | `TrackAnalyzer`, `analyze`, `analyze_file` and `analyze_album` |

## Track analysis

`TrackAnalyzer` makes all results in one pass through the audio. Give it blocks of interleaved audio with `add`, then call `finish`. The result (`TrackAnalysis`) has:

- The loudness: integrated loudness, loudness range, sample peak and true peak.
- The ReplayGain track gain and peak.
- The waveform data.
- The tempo, the beats and the beat grid.
- The key.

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

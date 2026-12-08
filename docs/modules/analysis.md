# dc_analysis

`dc_analysis` is layer 3 of core. It analyses tracks for the library, the players and the taggers. It uses `dc_base`, `dc_dsp` and `dc_formats`. When the build has `dc_media` (FFmpeg), it also decodes files.

This version has loudness, ReplayGain and waveform data. BPM, beat grid and key detection come later.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/analysis/replaygain.hpp` | `ReplayGain`, `track_replaygain`, `album_replaygain` and the tag text functions |
| `deckcast/analysis/waveform.hpp` | `WaveformBuilder`, `Waveform`, `overview` and the compact waveform format |
| `deckcast/analysis/track.hpp` | `TrackAnalyzer`, `analyze`, `analyze_file` and `analyze_album` |

## Track analysis

`TrackAnalyzer` makes all results in one pass through the audio. Give it blocks of interleaved audio with `add`, then call `finish`. The result (`TrackAnalysis`) has:

- The loudness: integrated loudness, loudness range, sample peak and true peak.
- The ReplayGain track gain and peak.
- The waveform data.

`TrackAnalysisOptions` turns off the parts that are not necessary. The true peak takes more than half of the analysis time.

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

## Speed

`BM_TrackAnalysis` analyses 10 s of stereo audio at 44.1 kHz. On the benchmark computer (release build):

| Options | Time for 10 s of audio |
| --- | --- |
| Loudness with true peak, and waveform | 81 ms |
| Loudness without true peak | 11 ms |
| Waveform only | 25 ms |

Thus a track of 5 minutes takes approximately 2.4 s with all parts, without the decoding time.

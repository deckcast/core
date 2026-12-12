# dc_mastering

`dc_mastering` is layer 3 of core. It masters tracks and albums that are in memory, for example before Ripper writes a CD, or after Air or Floor records a set. It uses `dc_base`, `dc_dsp`, `dc_formats` and `dc_cd`. It also exports a mastered album as a DDP master for CD replication.

The chain runs offline. It allocates and goes through the audio more than once, so do not use it on the audio thread. Use a worker thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/mastering/mastering.hpp` | `EqBand`, `MasteringSettings`, `CdEncoding`, `HdcdCheck`, `MasteringReport`, `master_track`, `master_album` and `check_hdcd` |
| `deckcast/mastering/disc.hpp` | `DiscTrack`, `DiscInfo`, `DiscPlan`, `disc_layout`, `disc_audio_source` and `export_ddp` |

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

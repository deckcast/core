# dc_mastering

`dc_mastering` is layer 3 of core. It masters tracks and albums that are in memory, for example before Ripper writes a CD, or after Air or Floor records a set. It uses `dc_base`, `dc_dsp` and `dc_formats`.

The chain runs offline. It allocates and goes through the audio more than once, so do not use it on the audio thread. Use a worker thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/mastering/mastering.hpp` | `EqBand`, `MasteringSettings`, `MasteringReport`, `master_track` and `master_album` |

## The chain

The steps run in this order:

1. A 2nd-order high-pass filter against rumble (`high_pass_hz`, 30 Hz by default).
2. The EQ filters (`eq`): peaking, shelf and other biquad filters from `dc_dsp`. Set `eq_phase` to `linear` for linear-phase EQ (see below).
3. The three-band compressor (`multiband`), when it is set.
4. A gain to the loudness target (`target_lufs`, -14 LUFS by default), or the fixed `gain_db`.
5. The look-ahead limiter (`limiter`). The chain removes its delay, so the output has the same length and timing as the input.
6. Dither to `dither_bits` (16 by default) with `noise_shaping` (Lipshitz by default). Set `dither_bits` to none to keep float output.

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

## Tests and benchmark

The tests use test music with drum-like peaks. They check these results:

- the loudness target, the true peak ceiling and the 16-bit grid
- a pass-through without a change
- linear-phase EQ: an impulse keeps its place with a symmetric response, the minimum-phase EQ does not, and both give +6 dB at the centre of a +6 dB band
- an album that keeps the difference between its tracks
- a target that cannot be reached
- the refusals, silence and a cancel

`dc_mastering_bench` measures the whole chain with the three-band compressor on 10 s of stereo audio.

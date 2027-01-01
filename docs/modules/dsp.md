# dc_dsp

`dc_dsp` is layer 2 of core. It has the basic signal processing parts that the mixer, the effects and the meters use. It uses `dc_base`, libebur128 (MIT) and PFFFT (FFTPACK licence).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/dsp/gain.hpp` | `db_to_gain`, `gain_to_db`, `apply_gain` and `GainRamp` |
| `deckcast/dsp/fade.hpp` | `FadeCurve`, fade gains, crossfade gains and the DJ crossfader (`crossfader_gains`) |
| `deckcast/dsp/biquad.hpp` | `make_biquad`, `magnitude_db` and the `Biquad` filter |
| `deckcast/dsp/eq.hpp` | `ThreeBandEq`: low shelf, mid peak and high shelf |
| `deckcast/dsp/meter.hpp` | `peak`, `rms` and `PeakMeter` |
| `deckcast/dsp/loudness.hpp` | `LoudnessMeter`: loudness (LUFS), loudness range and true peak |
| `deckcast/dsp/fft.hpp` | `RealFft` (FFT of real signals), `ComplexInverseFft` and `hann_window` |
| `deckcast/dsp/linear_phase.hpp` | `design_linear_phase_fir`, `linear_phase_taps_for`, `FirConvolver` and `filter_linear_phase` |
| `deckcast/dsp/denormal.hpp` | `DenormalGuard`: flushes denormal floats to zero on the current thread |
| `deckcast/dsp/dynamics.hpp` | `Compressor`, `ThreeBandCrossover`, `MultibandCompressor` and `Limiter`, for mastering |
| `deckcast/dsp/stretch_delay.hpp` | `StretchDelay`: a delay that becomes longer or shorter without a change of the pitch |
| `deckcast/dsp/dsd.hpp` | `DsdToPcm` (DSD to PCM conversion), `PcmToDsd` and `PcmToDsdOptions` (PCM to DSD conversion), `dop_pack` and `dop_unpack` |
| `deckcast/dsp/dsd_edit.hpp` | `process_dsd_region`, `apply_dsd_gain` and `apply_dsd_fade` (DSD edits through DXD), `DsdFrameRange`, `DxdProcessor` and `DsdEditResult` |
| `deckcast/dsp/dst.hpp` | `DstDecoder` (DST decoding of SACD and DSDIFF frames) and `DstFrameInfo` |
| `deckcast/dsp/dst_encoder.hpp` | `DstEncoder` (DST encoding of DSD frames), `DstEncoderOptions` and `DstEncodeInfo` |
| `deckcast/dsp/hdcd.hpp` | `HdcdDecoder` (HDCD decoding), `HdcdOptions`, `HdcdChannelStats`, `HdcdReport`, `HdcdEncoder` (HDCD mastering), `HdcdEncoderOptions` and `HdcdEncodeResult` |
| `deckcast/dsp/dither.hpp` | `Dither` (TPDF dither and noise shaping) and `float_to_int16` |
| `deckcast/dsp/processor.hpp` | The `InPlaceProcessor` concept, `process_chain`, `process_each`, `reset_each` and `for_each_block` |

## Real-time use

All `process`, `set`, `set_target`, `set_gains` and `reset` functions in this library are safe on the audio thread. They do not allocate, lock or do I/O. The test `DspRealtime.NoAllocationInProcess` checks this.

Make each object before real-time use. Some constructors calculate coefficients.

## Audio layout

All `process` functions use interleaved `float` samples. The span holds `frames × channels` samples. `Biquad` and `PeakMeter` process up to 8 channels. They do not change the channels above 8.

## In-place processors

`InPlaceProcessor` is a C++20 concept. A type satisfies it when it has `reset()` and `process(samples, channels)`, and both are `noexcept`. `Biquad`, `ThreeBandEq`, `Compressor`, `MultibandCompressor` and `Dither` satisfy it. Each header checks this with `static_assert`.

The concept does not use virtual functions. The calls stay direct, so the compiler can inline them on the audio thread. Use `fx::Effect` when you must select an effect at run time.

Use these helpers to run processors:

- `process_chain(block, channels, a, b, c)` runs each processor over the block, in order.
- `process_each(range, block, channels)` and `reset_each(range)` run each processor of a range.
- `for_each_block(samples, channels, block_frames, function)` cuts the samples into blocks of whole frames. The last block can be shorter.

`GainRamp`, `Limiter`, `FirConvolver` and `PeakMeter` do not satisfy the concept, because their `reset()` or `process()` has different arguments. The benchmark `BM_ProcessorChain` measures the helpers.

## Gain

- `db_to_gain` and `gain_to_db` convert between decibels and linear gain. `silence_db` (-120 dB) is the value for silence.
- `GainRamp` changes a gain over a fixed number of frames. Use it for each fader and each gain knob, to prevent clicks. All channels of one frame get the same gain.

## Fades and the crossfader

`FadeCurve` has four shapes:

| Curve | Result |
| --- | --- |
| `linear` | The gain moves in a straight line. The level decreases at the middle of a crossfade. |
| `equal_power` | The total power stays constant during a crossfade. |
| `logarithmic` | The level in decibels moves in a straight line from -60 dB to 0 dB. |
| `s_curve` | The gain moves slowly at the two ends and quickly in the middle. |

`crossfader_gains(x, contour)` gives the gains of the two sides of a DJ crossfader. `x` goes from -1 (left) to 1 (right). `contour` goes from 0 to 1:

- At 0, the gains follow an equal-power curve over the full travel.
- At 1, the two sides stay at full gain until the fader is near the edge. Use this for scratching.

The product sets the curve and the contour. Core does not set default values for them.

## Filters

`make_biquad` calculates coefficients from the formulas in Robert Bristow-Johnson's "Audio EQ Cookbook". The types are low-pass, high-pass, band-pass, notch, peaking, low shelf and high shelf. Frequencies outside the valid range are clamped.

`Biquad` uses the transposed direct form II. `set` keeps the filter state, so a change of coefficients does not click. Call `reset` after a seek.

`ThreeBandEq` has three filters in series. The product sets the corner frequencies through `ThreeBandEqConfig`. A band gain of 0 dB does not change the audio. A large cut, for example -40 dB, operates as a "kill".

## Meters

`PeakMeter` has a level and a held peak for each channel. The audio thread calls `process`. The UI thread reads `level` and `held_peak`. These values are atomic, so a lock is not necessary.

- The level follows a new peak immediately. Then it falls at `release_db_per_s`.
- The held peak stays for `hold_ms`. Then it falls at the same rate.

## Loudness

`LoudnessMeter` measures loudness to EBU R128 and ITU-R BS.1770-4. It uses libebur128.

| Function | Value |
| --- | --- |
| `momentary_lufs` | Loudness of the last 400 ms |
| `short_term_lufs` | Loudness of the last 3 s |
| `integrated_lufs` | Gated loudness of all audio (absolute gate -70 LUFS, relative gate -10 LU) |
| `loudness_range_lu` | Loudness range (EBU Tech 3342) |
| `sample_peak`, `true_peak` | Largest peak of all channels, linear. The true peak uses 4 times oversampling below 96 kHz |

Silence gives `silence_lufs` (negative infinity).

`LoudnessMeter::create` makes the meter and allocates its memory. After that, `process` does not allocate: the meter keeps a histogram of block loudness, not a list of blocks. Thus you can use the meter on the audio thread, and its memory does not grow with the length of the audio. `reset` allocates again.

For a live display, the audio thread calls `process`. Each 100 ms of audio, `process` publishes the momentary, short-term and integrated loudness and the true peak. The UI thread reads them with `reading()`, which uses atomic values. For file analysis, set `publish_readings` to false. Each publish calculates the momentary and short-term loudness again from 3 s of audio, so it costs more than the measurement.

### Channels

The weight of each channel comes from its role (`LoudnessChannel`). Without a layout in the options, the meter uses this layout:

| Channels | Layout |
| --- | --- |
| 1 | Left. With `dual_mono`, the channel counts twice (+3 dB), as on two speakers |
| 2 | Left, right |
| 3 to 5 | L, R, C, Ls, Rs |
| 6 | L, R, C, LFE (not measured), Ls, Rs: the WAV and FFmpeg order |
| More than 6 | The channels after the sixth are not measured |

### Several meters

`LoudnessMeter::integrated_lufs(meters)` gives the loudness of several meters together, for example the tracks of an album. All meters must use the same options.

### Speed

The true peak costs approximately three quarters of the measurement time. On the benchmark computer, a stereo meter measures 38 million frames each second without true peak and 9 million with true peak (`BM_LoudnessMeterAnalysis`). A live meter with published readings measures 6 million frames each second (`BM_LoudnessMeterLive`).

## Dynamics

These parts are for the mastering chain (`dc_mastering`). Their `process` functions are real-time safe. Their constructors allocate. All channels get the same gain (stereo link), from the loudest channel.

### Compressor

`Compressor` is a feed-forward compressor with a peak detector. `CompressorSettings` has the threshold, the ratio, the knee width, the attack and release times and the makeup gain. `compressor_gain_db()` gives the static curve. The soft knee is quadratic and centred on the threshold. The attack and release times are the times for 63 % of a change. `gain_reduction_db()` gives the value for a meter.

### Crossover and three-band compressor

`ThreeBandCrossover` splits audio into a low, a mid and a high band with 4th-order Linkwitz-Riley filters (24 dB/octave). Each band is -6 dB at its crossover frequency. The low band also goes through the all-pass of the upper crossover, so that the sum of the three bands has a flat magnitude response.

`MultibandCompressor` splits the audio, compresses each band with its own `CompressorSettings` and adds the bands. With a ratio of 1 in all bands, the output has the same magnitude spectrum as the input. It processes in blocks of a size that the constructor sets, with buffers that the constructor allocates.

### Limiter

`Limiter` is a look-ahead peak limiter. No output sample is above `ceiling_db`. It works in these steps for each frame:

1. It calculates the gain that the frame needs (ceiling divided by the peak of the loudest channel).
2. It takes the minimum of that gain over the look-ahead window (a sliding minimum).
3. It lets the gain rise slowly with the release time, but fall at once.
4. It averages the gain over the window. Thus the gain falls smoothly and reaches the needed value when the peak comes out of the delay line.

The output is late by `latency()` frames (the look-ahead, 2 ms by default). The limit is for sample peaks. The true peak between samples can be up to about 0.5 dB higher, so keep a margin, for example a ceiling of -1 dBFS. Measure the true peak with `LoudnessMeter`.

## Delay with a variable length

`StretchDelay` is the audio part of a broadcast delay. `dc::broadcast::DelayControl` calculates the length that the delay must have. The control thread gives this length to `set_target()`, and `process()` follows it on the audio thread.

- To become longer, the delay goes back to older audio. To become shorter, it goes forward. Each jump is 2.5 to 20 ms, with a crossfade of 10 ms.
- `process()` finds the jump where the 10 ms of sound before the two places are the most similar (normalized cross-correlation). Thus the pitch does not change, and there is no click.
- The length changes by one frame at most for each three frames of audio. A target that is more than 0.25 s shorter makes one jump.
- `dump()` removes the newest audio, which did not go out yet. It also makes the target shorter in the same write.
- A target of 0 gives exactly no delay, and the audio does not change.

The constructor allocates the memory for the longest delay. `process()` is real-time safe. A stereo block of 512 frames uses 3.3 µs at a constant length and 7 µs as a mean while the delay becomes longer (`BM_StretchDelay`).

## Dither

`Dither` reduces float audio to 8 to 24 bits, for example to 16 bits before a CD is written. It adds TPDF dither (two uniform random values, ±1 LSB peak) and rounds to the grid of the bit depth. The output samples are exact multiples of one LSB and are in range, so `float_to_int16()` converts them exactly.

| `NoiseShaping` | Result |
| --- | --- |
| `none` | White noise. The error has a variance of 1/4 LSB² (dither and rounding) |
| `first_order` | Error feedback of the last error: less noise at low frequencies, more at high frequencies |
| `lipshitz` | The 5-tap "improved E-weighted" filter of Lipshitz, Wannamaker and Vanderkooy (J. Audio Eng. Soc., 1991), for 44.1 kHz. It moves the noise to the frequencies where the ear is least sensitive |

The random sequence comes from a seed, so the output is repeatable. Dither the audio only once, as the last step.

## DSD

`DsdToPcm` converts DSD bytes (first sample in bit 7) to interleaved float PCM in two FIR stages:

1. A low-pass at 100 kHz with decimation to 8 times the base rate (352.8 or 384 kHz). Tables of 256 values give the sum of 8 taps from one DSD byte.
2. A low-pass at about 21 kHz (for 44.1 kHz; 1023 taps) with decimation to the output rate. The dot product uses SSE or NEON.

The output rate is 1, 2, 4 or 8 times the base rate. The gain is +6 dB, so SACD 0 dB (50 % modulation) is PCM full scale. Output sample n is at input time n: the converter has no delay, so track cuts are exact. `finish()` pushes DSD silence through the filters and gives the last samples. `make()` allocates, so make the converter before the audio thread starts.

`dop_pack` puts 16 DSD bits and a marker (`0x05` and `0xFA` in turns) in each 24-bit sample (DoP 1.1). `dop_unpack` gives the DSD bytes back, and gives `ErrorCode::parse` when the markers are not there.

The benchmark `BM_DsdToPcm` measures one second of stereo DSD64 to 44.1 kHz, and of DSD256 to 176.4 kHz. `docs/specs/dsd.md` gives the plan.

### PCM to DSD

`PcmToDsd` converts float PCM to DSD64 to DSD512, for DSD masters from PCM and for DSD edits. The PCM rate is 1, 2, 4 or 8 times the base rate of the DSD rate (44.1 or 48 kHz). `process()` appends the DSD bytes of each channel, and `finish()` gives the last bytes. DSD sample n is at input time n: the converter has no delay. The gain is -6 dB, so PCM full scale is SACD 0 dB (50 % modulation), and `DsdToPcm` gives the PCM back.

1. A linear-phase FIR low-pass takes the PCM up to 8 times the base rate (352.8 or 384 kHz). The pass band ends at 0.4535 × the input rate (20 kHz at 44.1 kHz). A 3-tap boost cancels the droop of step 2.
2. Linear interpolation takes the signal up to the DSD rate.
3. A one-bit sigma-delta modulator of order 7 (or 5) makes the DSD. Its noise transfer function (NTF) has its zeros at the roots of the Legendre polynomial over 0 to 20 kHz, which give the least noise in the band, and Butterworth poles. A bisection selects the pole cut-off that makes the largest NTF gain 1.4 (`max_noise_gain`). `make()` designs the NTF, so no table of coefficients is necessary.
4. The modulator input is limited to +1.5 dB (59 % modulation). With the default settings, the modulator stays stable also for input that is clipped 12 dB above full scale. A higher `max_noise_gain` gives less noise, but above about 1.45 the modulator can become unstable near the limit. When the state of the modulator becomes too large, the modulator resets it and counts it in `modulator_resets()`. This is 0 for normal audio.

After a round trip through `DsdToPcm`, the noise below 20 kHz is about -122 dB below full scale for order 7 and -112 dB for order 5. The tests check the NTF, the byte counts for each rate, the round-trip noise, the stability at and above full scale, and the share of one bits. The benchmark `BM_PcmToDsd` converts one second of stereo 44.1 kHz to DSD64 and to DSD128: about 75 and 135 ms on the benchmark computer.

### DSD editing

`process_dsd_region` changes a range of SACD frames (1/75 s) of DSD audio. It decodes the range to DXD (8 times the base rate: 352.8 or 384 kHz), gives the DXD to a processor in blocks, and modulates it to DSD again with `PcmToDsd`. `apply_dsd_gain` and `apply_dsd_fade` use it for a gain and for a fade in or out. The processor sees each DXD sample of the range once, in order.

The new bits must join the old bits at each end of the range. A plain join adds a click: an error below 20 kHz of up to about -25 dB, because the modulator state of the new bits is not the state of the old bits. The edit makes the joins clean in these steps:

1. The decoder and the modulator run over two frames before and after the range. Near the ends of the range the DXD keeps its full band, so that the new bits stay near the old bits. Further inside, a 50 kHz low-pass removes the ultrasonic noise of the old bits, which can otherwise push the modulator into its clip limit.
2. Before the range, the old bits stay up to the first bit of the range. A very small DC offset in the first settle frame, whose bits the edit does not keep, sets the modulator state at the join. A search finds the offset that gives the least error.
3. Small impulses at the first DXD frames of the range cancel the rest of the error. Their sizes are the least-squares solution for the measured effect of each impulse. The effect is linear because an impulse there changes no bit before the range. From some modulator states the solution does not converge. Then the edit tries other offsets very near the best one, which give other states. If all fail, the join moves into the second frame before the range and is made as after the range (step 4), when that gives a smaller error.
4. After the range, the new bits continue into the second frame after it, up to the bit that gives the least error. A scan updates the error bit by bit with the measured response of the decoder to one bit. Most of the error comes from the difference of the running sums of the two streams, so a very small DC offset in the first frame after the range moves it, and a search finds the best offset. This offset stays in the new bits: less than 0.0001 of full scale for about 8 ms.

The bits before the range do not change. The bits after the range change only up to the join. Near the start or the end of the audio, where there is no space for a join, the new bits go to the start or the end. `DsdEditResult` gives the changed bits outside the range and the largest error that a join adds. Audio with peaks near SACD 0 dB at the ends of the range can give a larger error, because the full-band DXD there reaches the clip limit of the modulator. A sweep of 136 ranges, levels and gains at DSD64 and DSD128 gave errors below 3e-5. The tests check that this error is below 3e-5 of full scale (below the step of 16-bit audio) for DSD64 and DSD128, and that the audio outside the range does not change. The benchmark `BM_DsdEditGain` changes the level of one second of stereo DSD64: about 0.6 s on the benchmark computer, most of it for the two joins.

## DST

`DstDecoder` decodes DST (Direct Stream Transfer), the lossless coding of DSD on SACD discs and in DSDIFF files. Make one decoder for each stream with the channel count (1 to 6) and the bytes of one channel in a frame (4704 for DSD64, 9408 for DSD128, 18816 for DSD256). `decode(frame, out)` decodes one frame of 1/75 s into `output_bytes()` bytes: byte-interleaved by channel, with the earliest sample in the most significant bit, as in DSDIFF and in the plain frames of an SACD. The frames have no link to each other, so they can be decoded in any order and on more than one thread with one decoder each.

- A frame whose first bit is 0 holds plain DSD. The decoder copies it. A short plain frame gets DSD silence (0x69) at the end.
- A coded frame has segments over time with prediction filters (order 1 to 128) and probability tables, and an arithmetic code. For each bit, the filter predicts the bit from the last 128 bits of the channel, and the arithmetic decoder gives whether the prediction was right.
- A frame that breaks a rule of the format fails with `parse`. The output is then DSD silence. The rules: the segment lengths and counts, the table numbers, at most 2 × channels tables, the filter and table methods and ranges, a first code bit of 0, and at most 7 code bits that are not used.
- `last_frame()` gives whether the frame was coded, the number of filters and tables and the header size.

The decoder was written from a clean-room description of the format (the dirty side read the public sources and wrote the description; the decoder side read only the description). The tests decode the 8 vectors of that description (`libs/dsp/tests/dst`): plain and coded frames, one to five channels, all optional features of the header, and the DSD of a 1 kHz sine. They also check the refusals. `BM_DstDecodeFrame` measures one stereo and one five-channel frame: in a Release build about 700 and 240 frames each second, against 75 for real time.

### DST encoder

`DstEncoder` makes DST frames from plain DSD frames (the same layout as the output of `DstDecoder`). Make one encoder for each stream with the channel count (1 to 6) and the bytes of one channel in a frame. `encode(frame)` gives one coded frame, which `DstDecoder` decodes to the same bits.

- Each channel gets one prediction filter and one probability table for the whole frame. The filter is the linear predictor of the ±1 samples of the channel (Levinson-Durbin on the autocorrelation of the frame), scaled and rounded to 9-bit coefficients. The order is `DstEncoderOptions::order` (1 to 128, 64 by default).
- The encoder runs the prediction as the decoder does, counts how often each table entry sees a wrong prediction, and makes the table from the counts. Then it writes the arithmetic code of the bits, with the carry into the bits already written.
- The header uses one segment for each channel, plain coefficients and plain table entries, and no half-probability bits. The decoder reads all of these choices.
- When the coded frame is not smaller than the plain frame (for example for random bits), the encoder stores the plain DSD: a first byte of 0, then the frame. So a frame is at most channels × frame bytes + 1 bytes.
- With `DstEncoderOptions::verify` (on by default), the encoder decodes each coded frame and keeps the plain frame when the bits are not the same. `last_frame()` tells if that happened.

The encoder was written from the decoder of core: it makes the bitstream that the decoder reads. The decoder and the encoder share the bit helpers, the filter lookup, the prediction and the range split (`src/dst_internal.hpp`). The tests code PCM to DSD sines with one to six channels and filter orders 1 to 128, DSD silence, DSD128, random bits and the DSD of the decoder vectors, and decode each frame again. A stereo sine of PCM to DSD is coded to about 51 % of its size with order 64 (49 % with order 128). `BM_DstEncodeFrame` measures one stereo and one five-channel frame with the check decode.

## HDCD

`HdcdDecoder` decodes HDCD audio CDs. Make one decoder for each track, with the sample rate and the channel count (1 or 2). `process(input, output)` takes interleaved 16-bit samples and gives interleaved 32-bit samples. The blocks can have any size. `process` is real-time safe.

- Each channel carries control codes in the low bit of its samples. The bits are scrambled (1 + x^5 + x^23). A code is a 32-bit sync word and a payload of 8 bits (format A) or 16 bits (format B, with a check byte).
- A code selects peak extension and an attenuation of 0 to -7.5 dB. The code stays active for 2 s (`HdcdOptions::code_detect_ms`). A new code must come before that time ends.
- Without a code, the output is the input times 32768: 6 dB below 32-bit full scale. Peak extension expands the samples at or above 22913 into that 6 dB of headroom. The attenuation moves 1/256 dB for each sample down and 1/32 dB for each sample up.
- In stereo, the attenuation changes only when both channels select the same value (`HdcdOptions::process_stereo`).
- `stats(channel)` gives the counters of a channel, and `report()` gives the summary: HDCD found, the code formats, peak extension, the largest attenuation, the transient filter bit and the rejected codes. The transient filter bit has no effect, as in all open decoders.

The decoder is written from a clean-room description of the format, not from the code of other decoders. The tests put codes in test signals and check the gain steps, the timer, the stereo rule, peak extension and the rejected codes. `Hdcd.MatchesFfmpegVectors` compares the output with the FFmpeg `hdcd` filter on the 14 vectors of the clean-room work, when `DC_HDCD_VECTORS` names their folder: all samples are the same. The benchmark `BM_HdcdDecode` decodes 10 seconds of stereo audio with codes.

### HDCD encoder

`HdcdEncoder` makes 16-bit HDCD audio from a float master, for an audio CD. `encode(master)` takes the full track, because the gain plan looks ahead, and gives `HdcdEncodeResult`: the samples and what the codes select.

1. The encoder puts a format B code in the low bit of each channel every 250 ms (`code_interval_ms`). The first code ends on frame 47. Before it, the audio is plain 16-bit.
2. Peak extension is on for the whole track when the master has peaks above -6 dBFS (`peak_extend`). The encoder applies the inverse of the decoder's curve.
3. The gain step of each code is the largest that keeps the peaks of its time and of the two times next to it in range, up to `max_gain_index` (12 steps, 6 dB). Quiet passages are thus up to 6 dB louder on the 16-bit disc.
4. The encoder follows the decoder's gain from sample to sample (1/256 dB down, 1/32 dB up), so that the decoder output is correct also while the gain changes.
5. Each sample is rounded to 16 bits with TPDF dither. On the code samples, the encoder selects the nearest sample with the necessary low bit. Between the codes, the audio keeps its own low bits. When those bits make a sync word by chance, the encoder changes the last bit.

The decoder output is the master times 2^31. The tests decode the encoder output with `HdcdDecoder` and compare it with the master: in quiet passages the error is below 9 LSBs of 20 bits. On the steep top of the peak extension curve one 16-bit step is larger, up to about 200 LSBs of 20 bits (-68 dB). A file from the encoder also decodes with the FFmpeg `hdcd` filter to the same samples as `HdcdDecoder` (checked outside CI). The benchmark `BM_HdcdEncode` encodes 10 seconds of stereo.

## Denormals

When audio fades to silence, samples, gains and filter states become very small numbers (denormals). On most CPUs, arithmetic on denormals is 10 to 100 times slower. The benchmark `BM_GainSilenceTail` shows a gain that is 70 times slower on denormals.

`DenormalGuard` sets the current thread to flush denormals to zero while the guard exists. It uses FTZ and DAZ on x86 with SSE, and FZ on ARM64. On x86 without SSE (the 32-bit Linux build and Windows 9x) it does nothing; `DenormalGuard::supported()` gives false. `dc::audio::AudioOutput` puts a guard around each audio callback. Put one around offline processing loops too, for example analysis and export.

## Golden tests

`dc_dsp_golden_tests` (CTest label `golden`) compares the output of `Biquad` with reference files in `libs/dsp/tests/golden/`. The input is a sine sweep from 20 Hz to 20 kHz on the left channel and seeded white noise on the right channel, 8192 frames at 48 kHz. There is one reference file for each filter type.

`tools/make_dsp_golden.py` makes the files with NumPy and SciPy, so the reference does not share code with the C++ code. The low-pass and high-pass references come from `scipy.signal.butter`. The other references use the Audio EQ Cookbook formulas, written again in Python, and `scipy.signal.lfilter`.

The tolerance is −96 dBFS (the 16-bit noise floor). The current results are bit-exact for all types except the notch, which is −210 dBFS.

Run the script only when a reference must change, and commit the files that it writes:

```sh
pip install numpy scipy
python3 tools/make_dsp_golden.py libs/dsp/tests/golden
```

## FFT

`RealFft` transforms real signals with PFFFT 1.3.2, from the maintained fork on GitHub. PFFFT uses SSE on x86 and NEON on ARM, and plain C code on other processors.

- The size must be a multiple of 32 whose only prime factors are 2, 3 and 5, for example 1920 or 8000. `next_valid_size` gives the next valid size.
- `forward` gives `size / 2 + 1` complex bins, from 0 Hz to the Nyquist frequency. It does not scale the result.
- `inverse` scales the result by `1 / size`, so `inverse(forward(x))` gives `x`.
- `magnitudes` gives the magnitude of each bin.

`create` allocates all memory. After that, the transforms do not allocate. One object must not transform on two threads at the same time.

`hann_window(n)` gives a periodic Hann window for frames that overlap.

## Linear-phase filters

A linear-phase FIR filter delays all frequencies by the same time, so it changes the magnitude of the audio but not the phase relations. The mastering chain uses it for linear-phase EQ.

`design_linear_phase_fir(gain, sample_rate, taps)` makes a filter from a gain function (linear gain at a frequency in Hz):

1. It samples the gain on a grid with at least four times the taps, from 0 Hz to the Nyquist frequency.
2. It makes the zero-phase impulse response with an inverse FFT.
3. It moves the centre of the response to the middle of the filter and applies a Blackman window.

The filter has an odd number of taps and is exactly symmetric. Its delay is `(taps - 1) / 2` samples. More taps give a better match at low frequencies. `linear_phase_taps_for(sample_rate, lowest_hz)` gives about eight periods of the lowest frequency, from 1025 to 65537 taps (3841 taps for 100 Hz at 48 kHz). With that count, the test filter (a peaking band, a low shelf and a high shelf) is within 0.25 dB of the biquad response from 40 Hz to 16 kHz.

To make a gain function from biquads, add their `magnitude_db` values and convert the sum to a linear gain.

`FirConvolver` convolves one channel with a long filter by FFT (overlap-add). Each call to `process` takes one block of the size that `create` received. The output is the full convolution, with the delay of the filter. `create` allocates all memory, so `process` is safe on the audio thread. The FFT size is the next valid size of `block + taps - 1`.

`filter_linear_phase(interleaved, channels, taps)` filters audio in memory and removes the delay of the filter. The output has the same length and timing as the input. The filter sees silence before the start and after the end of the audio.

A strong, narrow band in a linear-phase filter causes pre-ringing: a small echo of the band before a sharp transient. Use wide bands, or the minimum-phase biquads, for drums with sharp attacks.

The tests compare the convolver with direct convolution for block sizes 1, 64, 100 and 4096. They check that an impulse stays at its place with a symmetric response, and that a sine at the centre of a +6 dB band gets +6 dB. `dc_dsp_bench` measures the design, the convolver and the offline filter (`BM_LinearPhaseDesign`, `BM_FirConvolver` and `BM_FilterLinearPhase`).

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
| `deckcast/dsp/fft.hpp` | `RealFft` (FFT of real signals) and `hann_window` |
| `deckcast/dsp/denormal.hpp` | `DenormalGuard`: flushes denormal floats to zero on the current thread |

## Real-time use

All `process`, `set`, `set_target`, `set_gains` and `reset` functions in this library are safe on the audio thread. They do not allocate, lock or do I/O. The test `DspRealtime.NoAllocationInProcess` checks this.

Make each object before real-time use. Some constructors calculate coefficients.

## Audio layout

All `process` functions use interleaved `float` samples. The span holds `frames × channels` samples. `Biquad` and `PeakMeter` process up to 8 channels. They do not change the channels above 8.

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

`RealFft` transforms real signals with PFFFT. PFFFT uses SSE on x86 and NEON on ARM, and plain C code on other processors.

- The size must be a multiple of 32 whose only prime factors are 2, 3 and 5, for example 1920 or 8000. `next_valid_size` gives the next valid size.
- `forward` gives `size / 2 + 1` complex bins, from 0 Hz to the Nyquist frequency. It does not scale the result.
- `inverse` scales the result by `1 / size`, so `inverse(forward(x))` gives `x`.
- `magnitudes` gives the magnitude of each bin.

`create` allocates all memory. After that, the transforms do not allocate. One object must not transform on two threads at the same time.

`hann_window(n)` gives a periodic Hann window for frames that overlap.

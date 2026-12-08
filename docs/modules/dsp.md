# dc_dsp

`dc_dsp` is layer 2 of core. It has the basic signal processing parts that the mixer, the effects and the meters use. It uses only `dc_base`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/dsp/gain.hpp` | `db_to_gain`, `gain_to_db`, `apply_gain` and `GainRamp` |
| `deckcast/dsp/fade.hpp` | `FadeCurve`, fade gains, crossfade gains and the DJ crossfader (`crossfader_gains`) |
| `deckcast/dsp/biquad.hpp` | `make_biquad`, `magnitude_db` and the `Biquad` filter |
| `deckcast/dsp/eq.hpp` | `ThreeBandEq`: low shelf, mid peak and high shelf |
| `deckcast/dsp/meter.hpp` | `peak`, `rms` and `PeakMeter` |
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

Loudness meters (LUFS) will come in a later phase, through libebur128.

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

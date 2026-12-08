#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the reference ("golden") files for the dc_dsp golden tests.

The script calculates the expected output with NumPy and SciPy, which are
independent of the C++ code:

- The input is a logarithmic sine sweep (left) and seeded white noise (right).
- Low-pass and high-pass filters with Q = 1/sqrt(2) come from scipy.signal.butter.
  A second-order Butterworth filter made with the bilinear transform is the
  same filter as the RBJ cookbook filter with that Q.
- The other filter types use the formulas of the Audio EQ Cookbook, written
  again here, and scipy.signal.lfilter runs them in double precision.

Run it only when a reference must change. Commit the WAV files that it writes.
It needs numpy and scipy (pip install numpy scipy).

Usage: make_dsp_golden.py OUTPUT_DIR
"""

import math
import pathlib
import struct
import sys

import numpy as np
from scipy import signal

RATE = 48000
FRAMES = 8192


def write_wav(path, stereo):
    """Writes a float32 stereo WAV file (WAVE_FORMAT_IEEE_FLOAT)."""
    data = np.asarray(stereo, dtype="<f4").reshape(-1)
    body = data.tobytes()
    fmt = struct.pack("<HHIIHH", 3, 2, RATE, RATE * 8, 8, 32)
    chunks = b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(body)) + body
    path.write_bytes(b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WAVE" + chunks)


def make_input():
    """Gives the test input: a sweep from 20 Hz to 20 kHz and seeded noise, as a FRAMES x 2 array."""
    t = np.arange(FRAMES) / RATE
    duration = FRAMES / RATE
    k = math.log(20000.0 / 20.0)
    sweep = 0.5 * np.sin(2 * math.pi * 20.0 * duration / k * (np.exp(t / duration * k) - 1.0))
    noise = np.random.default_rng(20261208).uniform(-0.5, 0.5, FRAMES)
    # Quantise to float32 first, because the C++ test reads float32 samples.
    return np.stack([sweep, noise], axis=1).astype(np.float32)


def cookbook(kind, freq, q, gain_db):
    """Gives (b, a) for one Audio EQ Cookbook filter, normalised so that a[0] is 1."""
    a_lin = 10.0 ** (gain_db / 40.0)
    w0 = 2.0 * math.pi * freq / RATE
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2.0 * q)
    if kind == "bandpass":
        b, a = [alpha, 0.0, -alpha], [1 + alpha, -2 * cw, 1 - alpha]
    elif kind == "notch":
        b, a = [1.0, -2 * cw, 1.0], [1 + alpha, -2 * cw, 1 - alpha]
    elif kind == "peaking":
        b = [1 + alpha * a_lin, -2 * cw, 1 - alpha * a_lin]
        a = [1 + alpha / a_lin, -2 * cw, 1 - alpha / a_lin]
    elif kind in ("low_shelf", "high_shelf"):
        s = 2.0 * math.sqrt(a_lin) * alpha
        sign = 1.0 if kind == "low_shelf" else -1.0
        b = [a_lin * ((a_lin + 1) - sign * (a_lin - 1) * cw + s),
             sign * 2 * a_lin * ((a_lin - 1) - sign * (a_lin + 1) * cw),
             a_lin * ((a_lin + 1) - sign * (a_lin - 1) * cw - s)]
        a = [(a_lin + 1) + sign * (a_lin - 1) * cw + s,
             -sign * 2 * ((a_lin - 1) + sign * (a_lin + 1) * cw),
             (a_lin + 1) + sign * (a_lin - 1) * cw - s]
    else:
        raise ValueError(kind)
    return np.array(b) / a[0], np.array(a) / a[0]


# The cases: name, filter type, frequency, Q, gain in dB. The C++ test has the same list.
CASES = [
    ("lowpass_1k", "lowpass", 1000.0, 1 / math.sqrt(2), 0.0),
    ("highpass_200", "highpass", 200.0, 1 / math.sqrt(2), 0.0),
    ("bandpass_2k", "bandpass", 2000.0, 2.0, 0.0),
    ("notch_50", "notch", 50.0, 5.0, 0.0),
    ("peaking_1k_plus6", "peaking", 1000.0, 1.0, 6.0),
    ("low_shelf_100_minus12", "low_shelf", 100.0, 0.7, -12.0),
    ("high_shelf_8k_plus4", "high_shelf", 8000.0, 0.7, 4.0),
]


def main():
    """Writes input.wav and one expected-output WAV file for each case."""
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    x = make_input()
    write_wav(out / "input.wav", x)
    for name, kind, freq, q, gain in CASES:
        if kind in ("lowpass", "highpass"):
            b, a = signal.butter(2, freq, btype="low" if kind == "lowpass" else "high", fs=RATE)
        else:
            b, a = cookbook(kind, freq, q, gain)
        y = signal.lfilter(b, a, x.astype(np.float64), axis=0)
        write_wav(out / f"biquad_{name}.wav", y)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

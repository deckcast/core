#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the small ONNX models of the dc_stems tests and benchmarks.

The models have the inputs, the outputs and the metadata of real models, but
they do not separate: each output is the input multiplied by a constant. Thus
the tests can calculate the expected stems, and they check the STFT, the
segments, the weights and the order of the stems without a real model.

- demucs_4stem.onnx: a Demucs model with the stems drums, bass, other and
  vocals. The spectrogram output of stem p is the input times SPEC_GAIN[p], and
  the time output is the input times WAVE_GAIN[p]. Thus stem p is the mix times
  SPEC_GAIN[p] + WAVE_GAIN[p], except near the ends of a segment, where the STFT
  of Demucs does not invert exactly. The drums have no spectrogram part, so the
  drums stem is exactly the mix times 0.6.
- demucs_bag-drums-bass-other.onnx and demucs_bag-vocals.onnx: the two files of
  a bag of models, with the same gains as demucs_4stem.onnx.
- mdx_half.onnx: an MDX-Net model (n_fft 2048, dim_f 1024, dim_t 16) whose
  output is the input times 0.5.

Run it only when a model must change. Commit the files that it writes.
It needs onnx and numpy (pip install onnx numpy).

Usage: make_test_models.py OUTPUT_DIR
"""

import math
import pathlib
import sys

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

SEGMENT = 16384
FRAMES = math.ceil(SEGMENT / 1024)
SOURCES = ["drums", "bass", "other", "vocals"]
SPEC_GAIN = [0.0, 0.2, 0.3, 0.4]
WAVE_GAIN = [0.6, 0.1, 0.15, 0.2]


def save(graph: onnx.GraphProto, path: pathlib.Path, meta: dict[str, str]) -> None:
    """Writes a model with metadata properties."""
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)])
    model.ir_version = 8
    for key, value in meta.items():
        entry = model.metadata_props.add()
        entry.key, entry.value = key, value
    onnx.checker.check_model(model)
    onnx.save(model, str(path))
    print(path)


def demucs(path: pathlib.Path, sources: list[str]) -> None:
    """Writes a Demucs test model that gives the stems of a list of sources."""
    index = [SOURCES.index(s) for s in sources]
    p = len(sources)
    spec_gain = np.array([SPEC_GAIN[i] for i in index], np.float32).reshape(1, p, 1, 1, 1)
    wave_gain = np.array([WAVE_GAIN[i] for i in index], np.float32).reshape(1, p, 1, 1)
    nodes = [
        helper.make_node("Unsqueeze", ["spec", "axis1"], ["spec5"]),
        helper.make_node("Mul", ["spec5", "spec_gain"], ["spec_out"]),
        helper.make_node("Unsqueeze", ["mix", "axis1"], ["mix4"]),
        helper.make_node("Mul", ["mix4", "wave_gain"], ["wave_out"]),
    ]
    graph = helper.make_graph(
        nodes,
        "demucs_test",
        [
            helper.make_tensor_value_info("mix", TensorProto.FLOAT, [1, 2, SEGMENT]),
            helper.make_tensor_value_info("spec", TensorProto.FLOAT, [1, 4, 2048, FRAMES]),
        ],
        [
            helper.make_tensor_value_info("spec_out", TensorProto.FLOAT, [1, p, 4, 2048, FRAMES]),
            helper.make_tensor_value_info("wave_out", TensorProto.FLOAT, [1, p, 2, SEGMENT]),
        ],
        [
            numpy_helper.from_array(np.array([1], np.int64), "axis1"),
            numpy_helper.from_array(spec_gain, "spec_gain"),
            numpy_helper.from_array(wave_gain, "wave_gain"),
        ],
    )
    save(graph, path, {
        "deckcast.layout": "demucs-cac-v1",
        "deckcast.model": "demucs_test",
        "deckcast.sources": ",".join(sources),
        "deckcast.sample_rate": "44100",
        "deckcast.segment": str(SEGMENT),
        "deckcast.nfft": "4096",
        "deckcast.hop": "1024",
    })


def mdx(path: pathlib.Path) -> None:
    """Writes an MDX-Net test model whose output is half of its input."""
    shape = ["batch", 4, 1024, 16]
    graph = helper.make_graph(
        [helper.make_node("Mul", ["input", "half"], ["output"])],
        "mdx_test",
        [helper.make_tensor_value_info("input", TensorProto.FLOAT, shape)],
        [helper.make_tensor_value_info("output", TensorProto.FLOAT, shape)],
        [numpy_helper.from_array(np.array(0.5, np.float32), "half")],
    )
    save(graph, path, {})


def main() -> int:
    """Writes all test models."""
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    demucs(out / "demucs_4stem.onnx", SOURCES)
    demucs(out / "demucs_bag-drums-bass-other.onnx", ["drums", "bass", "other"])
    demucs(out / "demucs_bag-vocals.onnx", ["vocals"])
    mdx(out / "mdx_half.onnx")
    return 0


if __name__ == "__main__":
    sys.exit(main())

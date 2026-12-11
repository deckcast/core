#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exports a pretrained HT-Demucs v4 model to ONNX files for dc_stems.

ONNX has no complex STFT, so the export keeps the STFT and the inverse STFT
out of the graph. dc_stems calculates them in C++ (see docs/modules/stems.md,
"Demucs model files"). The graph has the two neural network branches only:

  inputs   mix       float32 [1, 2, L]           the stereo audio of one segment
           spec      float32 [1, 4, 2048, T]     the complex spectrogram of mix
                                                 (real and imaginary parts of
                                                 each channel, "CaC" layout)
  outputs  spec_out  float32 [1, P, 4, 2048, T]  the spectrogram of each stem
           wave_out  float32 [1, P, 2, L]        the time branch of each stem

L is the training segment of the model (343980 samples for 7.8 s at 44.1 kHz),
T = ceil(L / 1024), and P is the number of stems that the file provides.

A bag of models (htdemucs_ft) has one specialist model for each stem. The
script writes one file for each model, and each file provides only its stem.
Thus a caller that needs only the vocals runs one model, not four.

Each file has these metadata properties:

  deckcast.layout       "demucs-cac-v1"
  deckcast.model        the Demucs model name, for example "htdemucs_ft"
  deckcast.sources      the stems of the outputs, in order, comma-separated
  deckcast.sample_rate  "44100"
  deckcast.segment      L
  deckcast.nfft         "4096"
  deckcast.hop          "1024"

The export is reproducible: the same packages give the same bytes on each
computer. The graph has no constants that the CPU calculates in a different
way on different computers (see stable_2d_sin_embedding).

Licence: the Demucs code is MIT. The licence of the pretrained weights is not
stated by the Demucs repository. See docs/licensing.md.

It needs torch, demucs and onnx (pip install torch demucs onnx).

Usage: export_demucs_onnx.py [--model htdemucs_ft] [--opset 17] OUTPUT_DIR
"""

import argparse
import math
import pathlib
import sys

import numpy as np
import onnx
import torch
import demucs.transformer
from einops import rearrange
from demucs.apply import BagOfModels
from demucs.htdemucs import HTDemucs
from demucs.pretrained import get_model


def stable_2d_sin_embedding(d_model, height, width, device="cpu", max_period=10000):
    """Calculates the 2D sine embedding of Demucs with the same bytes on each computer.

    The tracer stores this embedding in the graph as a constant. torch.exp,
    torch.sin and torch.cos use vector code that is different on different
    CPUs, and thus the last bit of some values changes. This function does the
    same float32 operations as demucs.transformer.create_2d_sin_embedding, but
    it calculates exp, sin and cos with the scalar math library in float64 and
    rounds the result to float32. The values are different from the Demucs
    values by less than 2e-5 (torch.sin is less accurate for large phases).
    """
    if d_model % 4 != 0:
        raise ValueError(f"Cannot use sin/cos positional encoding with odd dimension (got dim={d_model})")
    half = d_model // 2
    scale = np.float32(-(math.log(max_period) / half))
    steps = np.arange(0, half, 2, dtype=np.float32) * scale
    div_term = np.array([math.exp(float(v)) for v in steps], dtype=np.float32)

    def table(count):
        """Returns sin and cos of position * div_term, shape [len(div_term), count]."""
        phase = np.arange(count, dtype=np.float32)[:, None] * div_term[None, :]
        sin = np.array([[math.sin(float(v)) for v in row] for row in phase], dtype=np.float32)
        cos = np.array([[math.cos(float(v)) for v in row] for row in phase], dtype=np.float32)
        return sin.T, cos.T

    sin_w, cos_w = table(width)
    sin_h, cos_h = table(height)
    pe = np.zeros((d_model, height, width), dtype=np.float32)
    pe[0:half:2] = sin_w[:, None, :]
    pe[1:half:2] = cos_w[:, None, :]
    pe[half::2] = sin_h[:, :, None]
    pe[half + 1::2] = cos_h[:, :, None]
    return torch.from_numpy(pe)[None].to(device)


class CoreNet(torch.nn.Module):
    """The HT-Demucs network without the STFT, for one model of a bag."""

    def __init__(self, model: HTDemucs, keep: list[int]):
        """Wraps a model. keep gives the source indexes that the outputs keep."""
        super().__init__()
        self.m = model
        self.keep = keep

    def forward(self, mix: torch.Tensor, spec: torch.Tensor):
        """Runs the network. The code is HTDemucs.forward between the STFT and the inverse STFT."""
        m = self.m
        x = spec
        B, C, Fq, T = x.shape
        mean = x.mean(dim=(1, 2, 3), keepdim=True)
        std = x.std(dim=(1, 2, 3), keepdim=True)
        x = (x - mean) / (1e-5 + std)
        xt = mix
        meant = xt.mean(dim=(1, 2), keepdim=True)
        stdt = xt.std(dim=(1, 2), keepdim=True)
        xt = (xt - meant) / (1e-5 + stdt)

        saved, saved_t, lengths, lengths_t = [], [], [], []
        for idx, encode in enumerate(m.encoder):
            lengths.append(x.shape[-1])
            inject = None
            if idx < len(m.tencoder):
                lengths_t.append(xt.shape[-1])
                tenc = m.tencoder[idx]
                xt = tenc(xt)
                if not tenc.empty:
                    saved_t.append(xt)
                else:
                    inject = xt
            x = encode(x, inject)
            if idx == 0 and m.freq_emb is not None:
                frs = torch.arange(x.shape[-2], device=x.device)
                emb = m.freq_emb(frs).t()[None, :, :, None].expand_as(x)
                x = x + m.freq_emb_scale * emb
            saved.append(x)
        if m.crosstransformer:
            if m.bottom_channels:
                b, c, f, t = x.shape
                x = rearrange(x, "b c f t-> b c (f t)")
                x = m.channel_upsampler(x)
                x = rearrange(x, "b c (f t)-> b c f t", f=f)
                xt = m.channel_upsampler_t(xt)
            x, xt = m.crosstransformer(x, xt)
            if m.bottom_channels:
                x = rearrange(x, "b c f t-> b c (f t)")
                x = m.channel_downsampler(x)
                x = rearrange(x, "b c (f t)-> b c f t", f=f)
                xt = m.channel_downsampler_t(xt)
        for idx, decode in enumerate(m.decoder):
            skip = saved.pop(-1)
            x, pre = decode(x, skip, lengths.pop(-1))
            offset = m.depth - len(m.tdecoder)
            if idx >= offset:
                tdec = m.tdecoder[idx - offset]
                length_t = lengths_t.pop(-1)
                if tdec.empty:
                    pre = pre[:, :, 0]
                    xt, _ = tdec(pre, None, length_t)
                else:
                    skip = saved_t.pop(-1)
                    xt, _ = tdec(xt, skip, length_t)

        S = len(m.sources)
        x = x.view(B, S, -1, Fq, T)
        x = x * std[:, None] + mean[:, None]
        xt = xt.view(B, S, -1, mix.shape[-1])
        xt = xt * stdt[:, None] + meant[:, None]
        return x[:, self.keep], xt[:, self.keep]


def split_bag(model) -> list[tuple[HTDemucs, list[int]]]:
    """Gives each model and the sources that it provides. A bag must have one-hot weights."""
    if not isinstance(model, BagOfModels):
        return [(model, list(range(len(model.sources))))]
    parts = []
    for sub, weights in zip(model.models, model.weights):
        keep = [i for i, w in enumerate(weights) if w != 0]
        if any(w not in (0, 1) for w in weights):
            sys.exit("The bag has weights that are not 0 or 1. dc_stems supports only one-hot bags.")
        parts.append((sub, keep))
    covered = sorted(i for _, keep in parts for i in keep)
    if covered != list(range(len(model.sources))):
        sys.exit("Each source must come from exactly one model of the bag.")
    return parts


def export(model_name: str, out_dir: pathlib.Path, opset: int) -> None:
    """Writes the ONNX files of a pretrained model into out_dir."""
    # The fused attention kernel of PyTorch has no ONNX form. Use the plain operators.
    torch.backends.mha.set_fastpath_enabled(False)
    # Keep the file the same on each computer: no folded constants, and an
    # embedding that does not depend on the vector code of the CPU.
    demucs.transformer.create_2d_sin_embedding = stable_2d_sin_embedding
    model = get_model(model_name)
    model.eval()
    parts = split_bag(model)
    for sub, keep in parts:
        if not isinstance(sub, HTDemucs):
            sys.exit(f"{model_name} is not an HT-Demucs (v4) model.")
        if not sub.cac or sub.nfft != 4096 or sub.hop_length != 1024:
            sys.exit("dc_stems supports only CaC models with nfft 4096 and hop 1024.")
    out_dir.mkdir(parents=True, exist_ok=True)
    for sub, keep in parts:
        segment = int(sub.segment * sub.samplerate)
        frames = math.ceil(segment / sub.hop_length)
        net = CoreNet(sub, keep).eval()
        mix = torch.randn(1, 2, segment)
        spec = torch.randn(1, 4, sub.nfft // 2, frames)
        sources = [sub.sources[i] for i in keep]
        suffix = "" if len(parts) == 1 else "-" + "-".join(sources)
        path = out_dir / f"{model_name}{suffix}.onnx"
        with torch.no_grad():
            torch.onnx.export(net, (mix, spec), str(path), input_names=["mix", "spec"],
                              output_names=["spec_out", "wave_out"], opset_version=opset, dynamo=False,
                              do_constant_folding=False)
        proto = onnx.load(str(path))
        meta = {
            "deckcast.layout": "demucs-cac-v1",
            "deckcast.model": model_name,
            "deckcast.sources": ",".join(sources),
            "deckcast.sample_rate": str(sub.samplerate),
            "deckcast.segment": str(segment),
            "deckcast.nfft": str(sub.nfft),
            "deckcast.hop": str(sub.hop_length),
        }
        for key, value in meta.items():
            entry = proto.metadata_props.add()
            entry.key, entry.value = key, value
        onnx.save(proto, str(path))
        print(f"{path}: {', '.join(sources)}")


def main() -> int:
    """Reads the arguments and exports the model."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output_dir", type=pathlib.Path)
    parser.add_argument("--model", default="htdemucs_ft", help="htdemucs, htdemucs_ft or htdemucs_6s")
    parser.add_argument("--opset", type=int, default=17)
    args = parser.parse_args()
    export(args.model, args.output_dir, args.opset)
    return 0


if __name__ == "__main__":
    sys.exit(main())

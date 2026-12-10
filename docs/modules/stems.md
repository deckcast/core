# dc_stems

`dc_stems` is layer 3 of core. It divides a stereo mix into stems with a neural network: vocals, drums, bass and other instruments, or vocals and instrumental. It uses `dc_base`, `dc_dsp` and ONNX Runtime.

CMake builds `dc_stems` only when `DC_WITH_STEMS` is ON. The default is OFF.

The model files do not come with core. The program gives the paths of the model files. See [Model files](#model-files) and [Licences of the model weights](#licences-of-the-model-weights).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/stems/stems.hpp` | `Stem`, `StemSet`, `Separator`, `open_demucs`, `open_mdx`, `open_separator`, `mdx_preset` and `without_vocals` |
| `deckcast/stems/spectrogram.hpp` | `DemucsSpectrogram` and `MdxSpectrogram`: the STFT of each model family |

## Model families

| Family | Stems | Speed | Use |
| --- | --- | --- | --- |
| HT-Demucs v4 (`htdemucs_ft`) | drums, bass, other, vocals | Slow | The main model. Run it as a library pre-pass. |
| MDX-Net of Ultimate Vocal Remover | instrumental and vocals | Faster | The fallback, and quick vocal removal. |

`htdemucs_ft` is a bag of 4 models. Each model gives one stem. When the program asks for some stems only, `dc_stems` runs only the models of those stems. Thus a vocal stem costs one model, not four.

Two MDX-Net models have presets (`mdx_preset`):

| File | Primary stem | Secondary stem |
| --- | --- | --- |
| `UVR-MDX-NET-Inst_HQ_3.onnx` | instrumental | vocals |
| `UVR_MDXNET_KARA_2.onnx` (karaoke) | instrumental, with the backing voices | vocals: the lead voice only |

The model gives the primary stem. The secondary stem is the mix minus the primary stem. For other MDX-Net models, set the `MdxOptions` values from the model data of Ultimate Vocal Remover.

## Separate stems

1. Open a separator. `open_separator` tries the model families in the order of the quality:
   - `Quality::best`: Demucs first. When the Demucs files do not open, MDX-Net.
   - `Quality::fast`: MDX-Net first. When the MDX-Net file does not open, Demucs.
2. Call `separate` with interleaved audio at 44.1 kHz, 1 or 2 channels. Give the stems that you need, or an empty list for all stems.
3. Read the stems from the `StemSet`. Each stem is interleaved stereo at 44.1 kHz, with the same frame count as the input.

```cpp
dc::stems::ModelFiles files;
files.demucs = {dir / "htdemucs_ft-drums.onnx", dir / "htdemucs_ft-bass.onnx",
                dir / "htdemucs_ft-other.onnx", dir / "htdemucs_ft-vocals.onnx"};
files.mdx = dir / "UVR-MDX-NET-Inst_HQ_3.onnx";
auto separator = dc::stems::open_separator(files, dc::stems::Quality::best);
if (!separator) { /* no model opens */ }
const dc::stems::Stem wanted[] = {dc::stems::Stem::vocals};
auto stems = separator.value()->separate(audio.samples, audio.channels, audio.sample_rate, wanted);
```

Rules:

- The models need 44.1 kHz. Resample other audio first, for example with `dc_media`. `separate` fails with `invalid_argument` for other rates and for more than 2 channels.
- Mono audio goes into both channels. The stems are stereo.
- The progress callback gets values from 0 to 1. Return false to cancel. Then `separate` fails with `conflict`.
- A separator is not thread-safe. Use one separator on one thread at a time.
- The separation is not real-time safe. Run it on a worker thread, for example a `dc::ThreadPool`.

### Vocal stems for analysis, Floor and Vox

- The vocal stem (`StemSet::find(Stem::vocals)`) is interleaved stereo at 44.1 kHz. Give it to `vocal_activity_from_stem` of `dc_analysis` with the rate 44100 and 2 channels.
- `without_vocals` gives the mix without the voices: the instrumental stem, or the sum of drums, bass and other. Floor plays a loop that needs vocal removal with this audio.
- For karaoke (Vox), the `UVR_MDXNET_KARA_2` model keeps the backing voices in the instrumental stem.

## Settings

`RuntimeOptions`:

| Value | Default | Effect |
| --- | --- | --- |
| `threads` | 0 | The threads of one model run. 0 lets ONNX Runtime select one thread for each core. |
| `execution_providers` | none | Providers to try before the CPU, for example `CoreML`. A provider that is not in the ONNX Runtime package is skipped with a log message. |

`DemucsOptions`:

| Value | Default | Effect |
| --- | --- | --- |
| `overlap` | 0.25 | The overlap of two segments, as in Demucs. |
| `shifts` | 0 | Extra passes with the audio moved by up to 0.5 s. The result is the mean of the passes. Each pass adds the time of one separation. |

`MdxOptions::denoise` runs the model also on the inverted spectrogram and keeps the mean. This removes some noise of the model. It doubles the time.

## How the separation works

### Demucs

The steps are those of `demucs.apply.apply_model`:

1. Remove the mean of the mono mix and divide by its standard deviation.
2. Divide the audio into segments of 7.8 s (343,980 samples) that overlap by 25 %. Each segment is centred on its part of the audio, with the audio around it where there is audio.
3. For each segment, calculate the STFT (`DemucsSpectrogram`) and run the model. The model has two outputs: a spectrogram and a waveform for each stem.
4. Add the inverse STFT of the spectrogram output to the waveform output.
5. Join the segments with triangular weights.
6. Multiply by the standard deviation and add the mean.

### MDX-Net

The steps are those of `SeperateMDX.demix` in Ultimate Vocal Remover 5.6, with the default overlap:

1. Put `n_fft / 2` zeros before the audio, and zeros after the audio.
2. Divide the audio into chunks of `hop × (dim_t - 1)` samples that overlap by `n_fft` samples.
3. For each chunk, calculate the STFT (`MdxSpectrogram`), keep the first `dim_f` bins, set the 3 lowest bins to 0, and run the model.
4. Calculate the inverse STFT, and join the chunks with a Hann window.
5. Multiply by `compensate`. This is the primary stem. The secondary stem is the mix minus the primary stem.

## Model files

### Demucs

ONNX cannot export the complex STFT of Demucs. Thus `tools/stems/export_demucs_onnx.py` exports the network without the STFT, and `dc_stems` calculates the STFT in C++.

```sh
pip install torch demucs onnx
python3 tools/stems/export_demucs_onnx.py --model htdemucs_ft out/
```

For `htdemucs_ft`, the script writes 4 files (`htdemucs_ft-drums.onnx` and the others), about 170 MB each. For `htdemucs`, it writes one file.

Each file has these tensors:

| Tensor | Shape | Contents |
| --- | --- | --- |
| input `mix` | [1, 2, L] | The audio of one segment, normalized |
| input `spec` | [1, 4, 2048, T] | The STFT of `mix`: real and imaginary parts of each channel |
| output `spec_out` | [1, P, 4, 2048, T] | The spectrogram of each stem |
| output `wave_out` | [1, P, 2, L] | The waveform part of each stem |

L is the segment length (343,980), T is `ceil(L / 1024)` (336) and P is the stem count of the file. The metadata of the file (`deckcast.layout`, `deckcast.sources`, `deckcast.segment` and others) tells `open_demucs` the stems and the segment.

### MDX-Net

The MDX-Net models of Ultimate Vocal Remover are ONNX files. Use them without change. The input and the output are [batch, 4, dim_f, dim_t].

## Accuracy

The results were compared with the reference programs on a 20 s test mix:

| Model | Reference | Difference (signal-to-difference ratio) |
| --- | --- | --- |
| `htdemucs_ft`, 4 stems | PyTorch `apply_model` (Demucs 4.1.0 from PyPI) | 59 dB to 92 dB for each stem |
| `UVR-MDX-NET-Inst_HQ_3` | The `demix` steps of UVR 5.6 with `torch.stft` | 123 dB |
| `UVR_MDXNET_KARA_2` | The same | 132 dB |

The Demucs difference comes from ONNX Runtime and PyTorch, not from the STFT: a NumPy version of the same steps gives the same difference.

## Speed

On a cloud computer with 4 CPU cores (ONNX Runtime 1.32, CPU only). The time is for 10 s of audio. The peak memory is for a 20 s file, with the program `dc_stems_separate`:

| Model | Time | Peak memory |
| --- | --- | --- |
| `htdemucs_ft`, 4 stems | about 21 s | about 4.0 GB |
| `htdemucs_ft`, vocals only | about 5 s | about 2.7 GB |
| `UVR-MDX-NET-Inst_HQ_3` | about 6.6 s | about 1.5 GB |
| `UVR_MDXNET_KARA_2` | about 3.3 s | about 1.1 GB |

ONNX Runtime keeps no memory arena between runs, so the 4 models of a bag do not each keep their peak memory.

## Tests and benchmarks

The tests use small test models in `libs/stems/tests/models`. `tools/stems/make_test_models.py` makes them. Each output of a test model is its input times a constant, so the tests can calculate the expected stems.

To test with real models, set `DC_TEST_STEMS_MODELS` to a folder with the `htdemucs_ft-*.onnx` files and `UVR-MDX-NET-Inst_HQ_3.onnx`. Without the variable, the test `RealModels.StemsAddUpToTheMix` is skipped.

`dc_stems_bench` measures the STFTs and the separation with the test models. Set `DC_BENCH_STEMS_MODELS` to a folder with real models to add `BM_RealModel`. CI has no real models.

The example program `dc_stems_separate` writes the stems of a WAV file:

```sh
dc_stems_separate --demucs out/htdemucs_ft-vocals.onnx --mdx UVR-MDX-NET-Inst_HQ_3.onnx --only vocals mix.wav stems/
```

## Licences of the model weights

Core does not include, download or redistribute model weights. The licence of the weights is not clear:

- HT-Demucs: the code is MIT. The Demucs repository does not give a licence for the pretrained weights. A request about the licence on the Hugging Face page of HTDemucs has no answer from the author.
- MDX-Net (Ultimate Vocal Remover): the UVR code is MIT. The UVR README asks developers who use the models to "honor the MIT license by providing credit to UVR and its developers". The model files have no licence file of their own.

Before a product ships or downloads weights, get a clear licence. This is necessary for the commercial build. See [licensing.md](../licensing.md).

# dc_stems

`dc_stems` is layer 3 of core. It divides a stereo mix into stems with a neural network: vocals, drums, bass and other instruments, or vocals and instrumental. It uses `dc_base`, `dc_dsp` and ONNX Runtime.

CMake builds `dc_stems` only when `DC_WITH_STEMS` is ON. The default is OFF.

The model files are not in the source code. `dc_stems` can download the default models from a GitHub release of core, or the program can give the paths of other model files. See [Download the models](#download-the-models), [Model files](#model-files) and [Licences of the model weights](#licences-of-the-model-weights).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/stems/stems.hpp` | `Stem`, `StemSet`, `Separator`, `open_demucs`, `open_mdx`, `open_separator`, `mdx_preset` and `without_vocals` |
| `deckcast/stems/models.hpp` | `model_downloads`, `ensure_model`, `ensure_default_models`, `http_fetch` and `default_model_folder` |
| `deckcast/stems/spectrogram.hpp` | `DemucsSpectrogram` and `MdxSpectrogram`: the STFT of each model family |

## Model families

| Family | Stems | Speed | Use |
| --- | --- | --- | --- |
| HT-Demucs v4 (`htdemucs`, or the bag `htdemucs_ft`) | drums, bass, other, vocals | Slow | The main model. Run it as a library pre-pass. |
| MDX-Net of Ultimate Vocal Remover | instrumental and vocals | Faster | The fallback, and quick vocal removal. |

`htdemucs` is one model for all 4 stems. It is the default download. `htdemucs_ft` is a bag of 4 fine-tuned models, with a little better quality and 4 times the time. In the bag, each model gives one stem. When the program asks for some stems only, `dc_stems` runs only the models of those stems. Thus a vocal stem costs one model, not four.

These MDX-Net models have presets (`mdx_preset`):

| File | Primary stem | Secondary stem |
| --- | --- | --- |
| `UVR-MDX-NET-Inst_HQ_4.onnx` (the default download) | instrumental | vocals |
| `UVR-MDX-NET-Inst_HQ_5.onnx` | instrumental | vocals |
| `UVR-MDX-NET-Inst_HQ_3.onnx` (the default download of `stems-models-v1`) | instrumental | vocals |
| `UVR_MDXNET_KARA_2.onnx` (karaoke) | instrumental, with the backing voices | vocals: the lead voice only |

The model gives the primary stem. The secondary stem is the mix minus the primary stem. For other MDX-Net models, set the `MdxOptions` values from the model data of Ultimate Vocal Remover.

## Download the models

The default models are assets of the GitHub release [`stems-models-v2`](https://github.com/deckcast/core/releases/tag/stems-models-v2) of core:

| File | Model | Size |
| --- | --- | --- |
| `htdemucs.onnx` | HT-Demucs v4, 4 stems | 174 MB |
| `UVR-MDX-NET-Inst_HQ_4.onnx` | MDX-Net, instrumental and vocals | 59 MB |

`ensure_default_models(folder, http_fetch())` makes sure that both files are in the folder, and gives the `ModelFiles` for `open_separator`. An empty folder uses `default_model_folder()`: `models/stems` in the data folder of the user. For each file:

1. When the file is in the folder with the correct size and SHA-256, the function does not download it.
2. Otherwise it downloads the file to `<name>.part`, checks the size and the SHA-256, and renames the file.
3. A file with the wrong size or SHA-256 is deleted, and the function fails with `parse`.

`http_fetch()` uses `dc_net` (libcurl). In a build without `dc_net`, it fails with `unsupported`. A program can give its own `Fetch`, for example to show the progress.

```cpp
auto files = dc::stems::ensure_default_models({}, dc::stems::http_fetch());
if (!files) { /* no network, or a bad download */ }
auto separator = dc::stems::open_separator(files.value(), dc::stems::Quality::best);
```

`tools/stems/models.json` lists the files, their SHA-256 and their sources. `libs/stems/src/models.cpp` has the same values; a unit test compares them.

### How the release is made

The workflow `stem-models` (`.github/workflows/stem-models.yml`) makes the release. It runs on a push to `main` that changes `models.json` or the export script, and by hand:

1. It finds the files that the release does not have yet.
2. `tools/stems/build_models.py` makes them: it exports `htdemucs` with `export_demucs_onnx.py` and the pinned Python packages of `models.json`, and it downloads the UVR file without change.
3. It checks the size and the SHA-256 of each file against `models.json`. When a file is different, the workflow stops and publishes nothing.
4. It uploads the files to the release. The release is not marked as the latest release of core.

### Check for newer models

`tools/stems/check_model_updates.py` checks the upstream sources:

- HT-Demucs: the latest `demucs` version on PyPI, new model signatures in `demucs/remote/files.txt` of the maintained Demucs repository, and the signature of `htdemucs`.
- MDX-Net: the next files of the series, for example `UVR-MDX-NET-Inst_HQ_5.onnx` after `UVR-MDX-NET-Inst_HQ_4.onnx`.
- Each pinned upstream file: a change of size.

The `stem-models` workflow runs the check each Monday. When an upstream model is newer, it opens the issue "Newer stem separation models upstream", or updates the open issue. To stop a report about a model that you do not want, add its name to `acknowledged` (MDX-Net) or its signature to `known_signatures` (Demucs) in `models.json`.

### Why `UVR-MDX-NET-Inst_HQ_4`

`stems-models-v2` uses `UVR-MDX-NET-Inst_HQ_4`, not the newer `UVR-MDX-NET-Inst_HQ_5`. On the multisong data set of MVSEP, the vocal SDR of the models is: `Inst_HQ_3` 9.38 dB, `Inst_HQ_4` 9.71 dB, `Inst_HQ_5` 9.45 dB ([MVSEP API list](https://mvsep.com/full_api)). `Inst_HQ_4` has the best result, and MVSEP uses it as its default. Thus `Inst_HQ_5` is in `acknowledged`. It has a preset, so you can use it with `files.mdx`.

To use a newer model:

1. Check its licence and its quality.
2. Change `models.json` and `libs/stems/src/models.cpp`: a new `release` name (for example `stems-models-v2`), the file, the size and the SHA-256. For an MDX-Net model, also add a preset in `stems.cpp`. Use `build_models.py` to get the size and the SHA-256.
3. Merge. The workflow publishes the new release. Old releases stay, so old programs can still download their models.

## Separate stems

1. Open a separator. `open_separator` tries the model families in the order of the quality:
   - `Quality::best`: Demucs first. When the Demucs files do not open, MDX-Net.
   - `Quality::fast`: MDX-Net first. When the MDX-Net file does not open, Demucs.
2. Call `separate` with interleaved audio at 44.1 kHz, 1 or 2 channels. Give the stems that you need, or an empty list for all stems.
3. Read the stems from the `StemSet`. Each stem is interleaved stereo at 44.1 kHz, with the same frame count as the input.

```cpp
dc::stems::ModelFiles files;
files.demucs = {dir / "htdemucs.onnx"};  // Or the 4 htdemucs_ft-*.onnx files of the bag.
files.mdx = dir / "UVR-MDX-NET-Inst_HQ_4.onnx";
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

The export gives the same bytes on each computer when the Python packages are the same. This is necessary, because the release workflow compares the SHA-256 of the file with `models.json`. To get this result, the script does two things:

- It does not fold constants. Constant folding calculates parts of the graph with the vector code of the CPU, and the last bit of a value can change between CPUs.
- It replaces the 2D sine embedding of Demucs with `stable_2d_sin_embedding`. The tracer stores this embedding as a constant. The function calculates `exp`, `sin` and `cos` with the scalar math library in float64, and rounds the result to float32. The values are different from the Demucs values by less than 2e-5, and the accuracy of the separation does not change.

### MDX-Net

The MDX-Net models of Ultimate Vocal Remover are ONNX files. Use them without change. The input and the output are [batch, 4, dim_f, dim_t].

## Accuracy

The results were compared with the reference programs on a 20 s test mix:

| Model | Reference | Difference (signal-to-difference ratio) |
| --- | --- | --- |
| `htdemucs`, 4 stems | PyTorch `apply_model` (Demucs 4.1.0 from PyPI) | 76 dB to 92 dB for each stem |
| `htdemucs_ft`, 4 stems | The same | 59 dB to 92 dB for each stem |
| `UVR-MDX-NET-Inst_HQ_3` | The `demix` steps of UVR 5.6 with `torch.stft` | 123 dB |
| `UVR_MDXNET_KARA_2` | The same | 132 dB |

The Demucs difference comes from ONNX Runtime and PyTorch, not from the STFT: a NumPy version of the same steps gives the same difference.

## Speed

On a cloud computer with 4 CPU cores (ONNX Runtime 1.32, CPU only). The time is for 10 s of audio. The peak memory is for a 20 s file, with the program `dc_stems_separate`:

| Model | Time | Peak memory |
| --- | --- | --- |
| `htdemucs`, 4 stems | about 5 s | about 2.7 GB |
| `htdemucs_ft`, 4 stems | about 21 s | about 4.0 GB |
| `htdemucs_ft`, vocals only | about 5 s | about 2.7 GB |
| `UVR-MDX-NET-Inst_HQ_3` | about 6.6 s | about 1.5 GB |
| `UVR-MDX-NET-Inst_HQ_4` and `UVR-MDX-NET-Inst_HQ_5` | about 5.8 s | about 1.3 GB |
| `UVR_MDXNET_KARA_2` | about 3.3 s | about 1.1 GB |

ONNX Runtime keeps no memory arena between runs, so the 4 models of a bag do not each keep their peak memory.

## Tests and benchmarks

The tests use small test models in `libs/stems/tests/models`. `tools/stems/make_test_models.py` makes them. Each output of a test model is its input times a constant, so the tests can calculate the expected stems.

To test with real models, set `DC_TEST_STEMS_MODELS` to a folder with `htdemucs.onnx` (or the `htdemucs_ft-*.onnx` files) and `UVR-MDX-NET-Inst_HQ_4.onnx`. Without the variable, the test `RealModels.StemsAddUpToTheMix` is skipped. The `linux-gcc` CI job downloads the files of the release with `build_models.py --from-release` and keeps them in a cache, so it runs this test.

`dc_stems_bench` measures the STFTs and the separation with the test models. Set `DC_BENCH_STEMS_MODELS` to a folder with real models to add `BM_RealModel` (`htdemucs.onnx` and `UVR-MDX-NET-Inst_HQ_4.onnx`). The CI benchmarks job gets the files of the release, so it measures the real models too.

The example program `dc_stems_separate` writes the stems of a WAV file:

```sh
dc_stems_separate --download --only vocals mix.wav stems/
dc_stems_separate --demucs out/htdemucs_ft-vocals.onnx --mdx UVR-MDX-NET-Inst_HQ_4.onnx --only vocals mix.wav stems/
```

## Licences of the model weights

The source code of core does not include model weights. The `stem-models` release of core redistributes `htdemucs` and `UVR-MDX-NET-Inst_HQ_4` (`stems-models-v1`: `UVR-MDX-NET-Inst_HQ_3`), and `dc_stems` downloads them from there. The licence of the weights is not clear:

- HT-Demucs: the code is MIT. The Demucs repository does not give a licence for the pretrained weights. A request about the licence on the Hugging Face page of HTDemucs has no answer from the author.
- MDX-Net (Ultimate Vocal Remover): the UVR code is MIT. The UVR README asks developers who use the models to "honor the MIT license by providing credit to UVR and its developers". The model files have no licence file of their own.

The release gives credit to Demucs and to UVR. Before the commercial build uses the weights, get a clear licence from the owners. See [licensing.md](../licensing.md).

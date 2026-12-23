# dc_fs_jobs

`dc_fs_jobs` is layer 3 of core. It has the long tasks on disc images and files that more than one program uses. Each task has progress and can be cancelled. The library uses only `dc_base` and `dc_fs`. It needs no disc drive, audio or network library.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs_jobs/image_convert.hpp` | `ImageConvertJob`, `plan_image_convert`, `image_output_losses`, `ImageOutput` and the names, keys and extensions of the containers |
| `deckcast/fs_jobs/checksums.hpp` | `ChecksumKind`, `ChecksumKinds`, `ChecksumSet`, `digest_file`, `checksum_file_text` and `write_checksum_files` |

## Image conversion

`ImageConvertJob` is a `Job` (see [Long tasks](base.md#long-tasks)). It opens an image with `open_disc_image()` and writes it as one of 25 containers.

```cpp
dc::fs_jobs::ImageConvertSettings settings;
settings.input = "disc.cue";
settings.output = "disc.nrg";
settings.format = dc::fs_jobs::ImageOutput::nero;
settings.checksums.set(dc::fs_jobs::ChecksumKind::sha256);
auto report = dc::fs_jobs::ImageConvertJob(settings).run(control);
```

- Call `plan_image_convert()` before the conversion. It gives the tracks of the input and a sentence for each part that the output does not keep.
- The steps have the names "Writing" and "Checksums". When there are checksums, "Writing" gets the first 80 percent of the progress.
- The writers of `dc_fs` give the image files their names when the image is complete. A cancel or a failure before that leaves no file.
- A cancel in the step "Checksums" keeps the complete image. It writes no checksum files.
- The job refuses an output that is a file of the input image. It refuses an output that exists, unless `overwrite` is true.

The facts of each container are in one table in `image_convert.cpp`: the key, the name, the extension, the writer and what the container does not keep. To add a container, add a value at the end of `ImageOutput`, a value in `kImageOutputs` and a row in the table.

## Checksums

One read of a file gives all the selected digests. There are 20 kinds, from CRC-16 to BLAKE3. `ChecksumSet` takes bytes in parts, for example the sectors of a track.

`write_checksum_files()` writes one file for each kind next to the main file, for example `disc.iso.sha256`. CRC-32 goes in an SFV file. The other files have the layout of the usual command-line tools (`md5sum`, `sha256sum`, `b2sum`, `b3sum`, `xxhsum`). An SFV file has a comment with the name of the program. Give this name in `ImageConvertSettings::generator`, or in the `generator` parameter. All the files get their names together, so a failure leaves no partial file.

## Tool

`dc_image_convert IMAGE OUTPUT [CHECKSUMS]` runs one conversion. The extension of `OUTPUT` selects the container. The program links only `dc_fs_jobs`.

## Benchmarks

`dc_fs_jobs_bench` has these benchmarks:

- `BM_ConvertImage16MiB/0`: convert a 16 MiB ISO file to BIN/CUE.
- `BM_ConvertImage16MiB/1`: the same conversion with MD5, SHA-1 and SHA-256 checksum files.
- `BM_AllChecksums16MiB`: calculate all 20 digests of a 16 MiB file in one read.

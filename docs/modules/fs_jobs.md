# dc_fs_jobs

`dc_fs_jobs` is layer 3 of core. It has the long tasks on disc images and files that more than one program uses. Each task has progress and can be cancelled. The library uses only `dc_base` and `dc_fs`. It needs no disc drive, audio or network library.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs_jobs/image_convert.hpp` | `ImageConvertJob`, `plan_image_convert`, `image_output_losses`, `ImageOutput` and the names, keys and extensions of the containers |
| `deckcast/fs_jobs/checksums.hpp` | `ChecksumKind`, `ChecksumKinds`, `ChecksumSet`, `digest_file`, `checksum_file_text` and `write_checksum_files` |
| `deckcast/fs_jobs/usb_write.hpp` | `UsbWriteJob`, `write_usb_devices`, `inspect_usb_image` and the texts for images, drives and results |
| `deckcast/fs_jobs/drive_image.hpp` | `DriveReadJob` and the names of the drive image formats |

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

## Writes to USB drives

`UsbWriteJob` writes one image to one or more drives and verifies them. **It erases the drives.** The program must ask the user first. Get the drives from `list_removable_drives()` of `dc_fs`, which never gives the system drive.

| Mode | Use | What the drive gets |
| --- | --- | --- |
| `as_is` | Hybrid ISOs, drive images and virtual disks | The bytes of the image from the first sector |
| `uefi` | ISOs with a UEFI boot file and no partition table | A FAT32 partition with the files, and an NTFS partition when a file has 4 GiB or more |

`inspect_usb_image()` reads the facts of an image. `UsbImageFacts::suggested_mode()` gives the mode that fits.

- The steps have the names "Writing" and "Verifying".
- A drive that fails is noted in its `UsbDriveResult`. The other drives continue.
- A cancel leaves the drives partly written.
- A `sources/install.wim` of 4 GiB or more is split into `.swm` parts when that is possible. Then the drive needs no NTFS partition.

## Images of drives

`DriveReadJob` reads all sectors of a drive into an image file: raw sectors, VHD, VHDX, VMDK, VDI or QCOW2. It calculates the MD5 of the drive during the read. With `verify`, it reads the image again and compares the MD5. The steps have the names "Reading" and "Verifying". The image gets its name when the read is complete.

To restore the image, write it to a drive with `UsbWriteJob` in the mode `as_is`.

## Tool

`dc_image_convert IMAGE OUTPUT [CHECKSUMS]` runs one conversion. The extension of `OUTPUT` selects the container. The program links only `dc_fs_jobs`.

## Benchmarks

`dc_fs_jobs_bench` has these benchmarks:

- `BM_ConvertImage16MiB/0`: convert a 16 MiB ISO file to BIN/CUE.
- `BM_ConvertImage16MiB/1`: the same conversion with MD5, SHA-1 and SHA-256 checksum files.
- `BM_AllChecksums16MiB`: calculate all 20 digests of a 16 MiB file in one read.
- `BM_UsbWrite16MiBTwoDrives`: write a 16 MiB image to two drives in memory and verify them.
- `BM_DriveRead16MiB`: read a 16 MiB drive in memory into an image file and verify the file.

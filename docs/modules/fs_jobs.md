# dc_fs_jobs

`dc_fs_jobs` is layer 3 of core. It has the long tasks on disc images and files that more than one program uses. Each task has progress and can be cancelled. The library uses only `dc_base`, `dc_formats` and `dc_fs`. It needs no disc drive, audio or network library.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs_jobs/image_convert.hpp` | `ImageConvertJob`, `plan_image_convert`, `image_output_losses`, `ImageOutput` and the names, keys and extensions of the containers |
| `deckcast/fs_jobs/data_build.hpp` | `DataBuildJob` and `plan_data_image`: a data disc image from files and folders |
| `deckcast/fs_jobs/mp3_disc.hpp` | The checks and the file names of a data disc for MP3 players |
| `deckcast/fs_jobs/host_tree.hpp` | The dates and the sorted entries of the folders of the computer |
| `deckcast/fs_jobs/checksums.hpp` | `ChecksumKind`, `ChecksumKinds`, `ChecksumSet`, `digest_file`, `checksum_file_text` and `write_checksum_files` |
| `deckcast/fs_jobs/usb_write.hpp` | `UsbWriteJob`, `write_usb_devices`, `inspect_usb_image` and the texts for images, drives and results |
| `deckcast/fs_jobs/drive_image.hpp` | `DriveReadJob` and the names of the drive image formats |
| `deckcast/fs_jobs/image_browse.hpp` | `ImageBrowser`, `open_image_browser`, `open_source_browser`, `open_disk_browser`, `describe_volume` and `safe_file_name` |
| `deckcast/fs_jobs/sample_bank_volume.hpp` | `SampleBankVolume` and `SampleFoldersVolume`: the sounds of sampler disks as WAV files |
| `deckcast/fs_jobs/disc_user_source.hpp` | `DiscUserSource`: the user data of a disc image as 2048-byte blocks |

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

## Data images

`DataBuildJob` makes an image (`.iso` or `.udf`) from files and folders. The image can have ISO 9660, Joliet and UDF, and boot images for BIOS and UEFI.

```cpp
dc::fs_jobs::DataBuildSettings settings;
settings.sources = {"Holiday"};
settings.output = "holiday.iso";
settings.program = "My Program";
auto report = dc::fs_jobs::DataBuildJob(settings).run(control);
```

- `plan_data_image()` gives the label and the exact size, and writes nothing.
- One folder alone gives its contents to the root folder. Two or more sources go in the root folder with their names.
- The image gets its name when it is complete. A cancel or a failure keeps an old image with that name.
- `apply_mp3_disc_preset()` sets the file systems and the file numbers for MP3 players. The report then has the check of `check_mp3_disc()`.
- With `previous`, the image is a new session of a multisession disc.

To write the image to a disc, use `DataBurnJob` of [`dc_disc_jobs`](disc_jobs.md).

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

## Image browser

`ImageBrowser` opens the file system of a disc image, a disk image, a floppy image or an archive. It lists folders, reads files and extracts files and folders. It never changes the image.

| Function | What it opens |
| --- | --- |
| `open_image_browser()` | An image file or an archive. It finds the container and the file system. |
| `open_disk_browser()` | A whole disk, for example a USB drive through `RawDriveSource` |
| `open_source_browser()` | A data track on a source of 2048-byte sectors |

```cpp
auto browser = dc::fs_jobs::open_image_browser("disc.iso");
if (browser.ok()) {
    auto files = browser.value()->list("/");
    auto report = browser.value()->extract("/PHOTOS", "copy");
}
```

- On a disc with more than one session, the browser opens the last session that has a data track. `BrowseOptions::session` selects a different session.
- When a session has more than one file system, `BrowseInfo::volumes` lists each one: ISO 9660, Rock Ridge, each Joliet descriptor, ISO 9660:1999, UDF, and HFS or HFS+. They are in the list also when they point to the same sectors. `BrowseOptions::volume` selects one by its number. `describe_volume()` gives its text for a list.
- `BrowseInfo::console` gives the game console of a disc, the title and the product number (`fs::ConsoleDiscInfo`).
- `BrowseOptions::keys` has the keys of the user for a Wii, Wii U or PlayStation 3 disc (`fs::read_disc_keys()`). Without a key that fits, the image still opens and `BrowseInfo::needs_keys` is true: a Wii or Wii U disc then has only the partitions that opened, and the files of a PlayStation 3 disc are visible but cannot be read.
- The browser opens the file systems of 3DO, Xbox, Xbox 360 and GameCube discs. When a disc has a game partition and an ordinary volume (Xbox), the browser opens the game partition, and `BrowseInfo::volumes` has both.
- A PC Engine, PC-FX or Jaguar disc has no file system. The browser shows its tracks as files.
- A disc can have its last volume in a later data track (Dreamcast). The browser reads files from all data tracks of the session.
- A CD-ROM XA file with Form 2 or interleaved sectors is a RIFF file of type CDXA with raw 2352-byte sectors, and a file of CD audio is a WAV file. A read of only 2048 bytes for each sector would lose data.
- On a hard disk image, the browser opens the first partition that it can read. `BrowseInfo::partitions` lists all the partitions.
- `extract()` changes the names that are not safe (`safe_file_name()`), so an image cannot write files outside the folder.
- `find_recoverable()` finds deleted files, lost files and the files of earlier sessions. `extract_recovered()` writes them.
- The `plan_...erase()` functions only make a plan. They erase nothing.
- The browser has no code for disc drives. To browse a disc in a drive, give `open_source_browser()` a source that reads the drive. The source must own the drive.
- Use one browser from one thread at a time. Run `extract()` and `find_recoverable()` on a worker thread.

- A sampler disk shows each sound as a WAV file. The "smpl" chunk of the file holds the loop and the root key (`add_wav_sampler_chunk()`). `read_wav_sampler_chunk()` reads them back. A sound without a loop at middle C has no chunk.
- A Fairlight CMI disk opens from a raw image, an ImageDisk file (.imd) or an HFE file. A voice file (.vc) also opens alone.

The browser can open ZIP, 7z, RAR and similar archives only when the build has libarchive.

| Source file | Contents |
| --- | --- |
| `image_browse.cpp` | Lists, reads and extracts |
| `image_browse_open.cpp` | Finds and opens discs, disks, partitions and archives |
| `image_browse_floppy.cpp` | Opens floppy images and sampler disks |
| `image_browse_recover.cpp` | Finds recoverable files and plans erases |
| `browse_volumes.cpp` | Shows archives, sampler files and files of raw sectors as volumes |

## Tool

`dc_image_convert IMAGE OUTPUT [CHECKSUMS]` runs one conversion. The extension of `OUTPUT` selects the container. The program links only `dc_fs_jobs`.

## Benchmarks

`dc_fs_jobs_bench` has these benchmarks:

- `BM_ConvertImage16MiB/0`: convert a 16 MiB ISO file to BIN/CUE.
- `BM_ConvertImage16MiB/1`: the same conversion with MD5, SHA-1 and SHA-256 checksum files.
- `BM_BuildDataImage16MiB`: make an image of 200 files with ISO 9660, Joliet and UDF.
- `BM_AllChecksums16MiB`: calculate all 20 digests of a 16 MiB file in one read.
- `BM_UsbWrite16MiBTwoDrives`: write a 16 MiB image to two drives in memory and verify them.
- `BM_DriveRead16MiB`: read a 16 MiB drive in memory into an image file and verify the file.
- `BM_ExtractImage16MiB`: extract a 16 MiB volume with 65 files from an ISO file (0) and from a BIN/CUE copy (1).

# Volume writer: details

This file gives the details of [fs-volume-writer.md](fs-volume-writer.md).

## Design

`VolumeWriter` is the public interface. `open_volume_writer()` reads the boot sector and makes the editor of the file system. Each editor is a subclass of `VolumeEditor` (`src/volume_editor.hpp`), which has the parts that all editors share:

- A cache of sectors (`bytes_at()`, `touch()`, `write_cached()`). It writes the changed sectors in order and empties itself above 4096 sectors.
- `write_runs()`: writes the data of a file to its clusters in 4 MiB parts, with the progress and the cancel.
- `DirtySectors`: the changed sectors of a bitmap or a FAT.
- `FolderListings<Item>`: the parsed entries of the last 64 folders. Each change updates the list in place, so a large folder is not read again after each add.
- The path helpers (`path_names()`, `child_path()`) and the check of Windows names (`bad_windows_name()`).

| Editor | File | What it writes |
| --- | --- | --- |
| `FatEditor` | `src/fat_editor.cpp` | FAT12, FAT16 and FAT32. Long name entries and a short 8.3 name with a `~n` tail. Each FAT copy and the FSInfo free count. A full folder gets one more cluster (the root folder of FAT12 and FAT16 cannot grow). |
| `ExfatEditor` | `src/exfat_editor.cpp` | The file, stream and name entries with the set checksum and the name hash. A file gets one contiguous run (no FAT chain) when there is one, else a FAT chain. A full folder gets one more cluster. The `VolumeDirty` flag is set during the change and cleared by `flush()`. |
| `NtfsEditor` | `src/ntfs_editor.cpp` | File records with `$STANDARD_INFORMATION`, `$FILE_NAME` and `$DATA` (resident for small files) or an empty `$I30` index. The index of the folder is made again with its B+tree (`$INDEX_ROOT`, `$INDEX_ALLOCATION`, `$BITMAP`). Only the changed index blocks are written. `$MFT` grows by 64 records when it is full. `$Bitmap`, the bitmap of `$MFT` and `$MFTMirr` are kept up to date. |

The NTFS record, index and `$MFT` code is shared with the NTFS image writer and the NTFS resize: `src/ntfs_build.hpp` (the attributes, the records and the index B+tree) and `src/ntfs_records.hpp` (`NtfsMft`: read, change and write the records of `$MFT`). The exFAT checksums are in `src/exfat_util.hpp`.

## Safety

- The NTFS editor refuses a volume with the dirty flag in `$Volume`, or with a `$LogFile` that has a client in use and no clean flag. Windows "Fast startup" and a removal without "Safely remove" leave a volume in this state. Before the first change, the editor fills `$LogFile` with FFh, as ntfsresize does, so that Windows does not replay old log records.
- The NTFS editor does not delete the system records (0 to 26) or a file with a hard link in another folder.
- The exFAT editor sets `VolumeDirty` at the first change. If the drive is removed before `flush()`, the system checks the volume at the next mount.
- A file name with a character that Windows does not allow (`\ / : * ? " < > |` or a control character), is refused. The names `.` and `..` and names longer than 255 bytes are refused too.

## Tests

`volume_writer_test.cpp` runs the same tests on FAT32, exFAT and NTFS images: add files of different sizes, make folders with parents, replace, rename, delete a folder tree, cancel an add, fill a folder past one cluster, and add files into the holes of a full volume. After each step, the files read the same with the reader of the file system. These checks were made on the images:

- `fsck.vfat -n` and `fsck.exfat -n`: no errors.
- `ntfsfix -n`, `ntfsresize -i -f`, `ntfsls` and `ntfscat`: no errors, and all 2308 files of `dc_ntfs_sample` read the same.

The Windows CI job runs `chkdsk` on the image of `dc_ntfs_sample`, which the NTFS editor changes after the image writer makes it (300 adds, a new folder tree, a 3 MiB file, a replace, renames and deletes). See `tools/ci_checks.json`.

## Benchmarks

`BM_VolumeWriterFill` in `fs_bench.cpp` adds small files to one folder of a FAT32, exFAT and NTFS image. 2000 adds to one folder (release build):

| File system | Time |
| --- | --- |
| FAT32 | 0.17 s |
| exFAT | 0.18 s |
| NTFS | 0.93 s |

NTFS is slower because each add makes the index B+tree of the folder again. Only the changed blocks are written.

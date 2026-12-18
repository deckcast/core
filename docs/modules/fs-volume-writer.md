# Volume writer

`deckcast/fs/volume_writer.hpp` changes the files and folders of a volume on a drive in place. It is the write side of the FAT, exFAT and NTFS readers. Use it for a USB drive, a memory card or a disk image file that is open as a `RawDrive`. The overview of the module is in [fs.md](fs.md). The design, the safety rules, the tests and the benchmarks are in [fs-volume-writer-details.md](fs-volume-writer-details.md).

| File system | Add file | Make folder | Rename | Delete | Conditions |
| --- | --- | --- | --- | --- | --- |
| FAT12, FAT16, FAT32 | Yes | Yes | Yes | Yes | Long names (VFAT) are written. |
| exFAT | Yes | Yes | Yes | Yes | The volume is not dirty. |
| NTFS | Yes | Yes | Yes | Yes | Clean volume: Windows closed it with a shut down or a safe removal. No compressed or encrypted files are made. |

## Use

1. Open the drive for write.
2. Call `can_write_volume()` to know if the writer knows the file system at the offset.
3. Call `open_volume_writer(drive, offset, bytes)`.
4. Call `add_file()`, `make_folder()`, `rename()` or `remove()`. A path has `/` between the names. The names match without regard to the case of ASCII letters, as on Windows.
5. Call `flush()` before the drive closes.

`add_file()` gets the data from a `FileDataReader` callback in 4 MiB parts. `AddFileOptions` has the time of the file, `replace` (write over a file with the same name), a progress callback and a cancel flag. A cancel removes the part of the file that was written.

Each change writes the data first, then the allocation, then the directory entries. If the change stops between two writes, the volume stays valid. At worst, some space is lost until a disk check.

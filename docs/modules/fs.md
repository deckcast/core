# dc_fs

`dc_fs` is layer 3 of core. It reads the file systems of discs, disks and image files. It uses `dc_base` and no other library. The plan for the full library is in [specs/disc-storage.md](../specs/disc-storage.md).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fs/block_source.hpp` | `BlockSource` (`block_size`, `block_count`, `read`, `read_bytes`), `MemorySource`, `FileSource` and `RangeSource` |
| `deckcast/fs/iso9660.hpp` | `DateTime`, `Extent`, `Entry`, `VolumeInfo`, `ReadLimits`, `IsoOptions`, `IsoVolume` (`info`, `root`, `list`, `find`, `read`, `walk`, `damaged`), `open_iso9660`, `has_iso9660`, `parse_record_date`, `parse_volume_date` and `joliet_to_utf8` |

## Block sources

A file system reader reads all data through a `BlockSource`. A source has a block size and a number of blocks, and is read only.

| Source | Use |
| --- | --- |
| `MemorySource` | Bytes in memory. The tests and small images |
| `FileSource` | An image file, such as an ISO file. `FileSource::open(path, 2048)` |
| `RangeSource` | A range of another source: one session of a disc, one partition of a disk, or one track of an image |

One source must be used by one thread at a time.

## ISO 9660 and Joliet

`open_iso9660(source, options)` reads the volume descriptors from block 16 of the session, to the terminator. It uses the Joliet names when the volume has a Joliet descriptor (levels 1, 2 and 3) and `prefer_joliet` is true. Set `session_start` to open an earlier session of a multisession disc: the descriptors are then 16 blocks after it. The extents of files are absolute block numbers on the source.

- `list` gives the entries of a folder without "." and "..". It removes the ";1" version from the names. A file of 4 GiB or more has a record for each extent; `list` gives one entry with all extents.
- `find` finds an entry from a path such as `/PHOTOS/IMG_0412.JPG`.
- `read` reads a file from a byte offset, across its extents.
- `walk` visits all entries.

The reader is safe on damaged images. A bad record ends the folder, and `damaged()` is then true. `walk` does not open a folder two times, so a loop in a damaged image ends. `ReadLimits` sets the deepest folder (64), the largest number of entries in one folder (1,000,000) and the largest folder (64 MiB). The fuzz test changes random bytes of a valid image 3000 times.

The reader does not read Rock Ridge, UDF or El Torito at this time. They come in the next steps of the plan.

## Benchmarks

`dc_fs_bench` has `BM_IsoWalk` (open a volume with 1600 files in 40 folders and walk it) and `BM_IsoRead` (read a file of 8 MiB in parts of 64 KiB).

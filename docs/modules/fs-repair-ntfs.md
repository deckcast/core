# dc_fs: repair of NTFS volumes

This file gives the change that the repair makes for each finding code of the NTFS checker. The overview is in [fs-repair.md](fs-repair.md). The codes are in [fs-check-details.md](fs-check-details.md). The changes follow the documented behavior of chkdsk.

The repair refuses a volume that has the memory image of a hibernated Windows or of Fast Startup (`windows-hibernated`). Windows would write its old data over the changes at the next start. Start Windows and shut it down in full before the repair. The check of the volume must also be able to read the boot sector and record 0 of `$MFT` (or its copy in `$MFTMirr`): without them, the repair gives the error of the check.

A file that loses its folder goes to `found.000` in the root folder, as chkdsk does it. When `found.000` is in use, the folder is `found.001`, and so on. A folder that is lost comes back as `DIR0000.CHK`, with its old files in it, except when an index entry still gives its old name and place. A file without a name comes back as `FILE0000.CHK`.

## Boot sector and system files

| Code | Change |
| --- | --- |
| `boot-mft-place`, `boot-mirror-place` | The boot sector and its backup get the correct cluster of `$MFT` or `$MFTMirr`. |
| `boot-backup-differs` | The boot sector goes to the backup boot sector. |
| `mft-record-damaged` | The copy of the record in `$MFTMirr` goes to `$MFT`. |
| `mirror-differs`, `mirror-record`, `mirror-read`, `mirror-size`, `mirror-missing` | `$MFTMirr` is written again from `$MFT`. |
| `mft-size-allocation` | The sizes of `$MFT` become the bytes of its clusters. |
| `mft-size-hides-records` | `$MFT` becomes larger when the hidden records are valid. Else their bits are cleared. |
| `mft-bitmap-missing`, `mft-bitmap-read`, `mft-bitmap-size` | The bitmap of `$MFT` is written again from the records. |
| `mft-bitmap-free-in-use`, `mft-bitmap-lost` | The bit of the record is set or cleared. |
| `system-record` | The record is made again with its name and its contents. `$LogFile` gets new clusters, `$Volume` gets no label, and `$Bitmap`, `$BadClus`, `$Boot`, `$AttrDef`, `$UpCase` and `$Secure` get the contents that NTFS gives them. |
| `system-name` | The record gets the name that NTFS gives it. |
| `attrdef-invalid`, `upcase-invalid`, `upcase-size`, `upcase-read` | The file is written again with the table of Windows. |
| `boot-file`, `badclus-missing`, `volume-information`, `log-missing` | The attribute is made again. |
| `log-not-clean` | `$LogFile` is filled with FFh, so that Windows makes a new log. The repair does this also when it makes other changes: the old log would undo them. |
| `volume-dirty` | The dirty flag is cleared when no problem is left. A volume that the repair cannot finish keeps the flag, and Windows runs chkdsk. |

## Records and attributes

| Code | Change |
| --- | --- |
| `record-torn`, `record-usa`, `record-signature`, `record-baad`, `record-attribute-offset`, `record-used-size` | The header is written again when the attributes after it are valid (`record-header`). Else the record is freed (`record-damaged`), and its name goes from the index of its folder. |
| `record-number`, `record-allocated-size`, `record-sequence-zero` | The field gets the correct value. |
| `attribute-length` | The length is calculated from the contents. When that is not possible, the record ends before the attribute. |
| `attribute-end` | The end marker is written after the last attribute. |
| `attribute-order` | The attributes are sorted by type, name and first cluster. |
| `attribute-type`, `attribute-duplicate` | The attribute is removed. |
| `attribute-name` | The name is removed, and the contents stay. An index attribute is removed, and its index is made again. |
| `attribute-value` | The data of a file is cut to the bytes of the attribute. Another attribute is removed. |
| `attribute-alignment` | The value moves to an offset that is a multiple of 8. |
| `attribute-sizes`, `attribute-initialized`, `attribute-allocated`, `compressed-size` | The sizes are calculated from the runs. The data size and the initialized size become smaller when they are too large. |
| `runs-invalid` | The data of a file is cut before the first run that is not valid. Another attribute is removed. |
| `runs-vcn` | The runs and the last cluster number become equal: the allocated size tells which one is correct. |
| `runs-gap` | The parts after the gap are removed. |
| `compression-unit` | The unit becomes 16 clusters, or 0 for an attribute without compression. |
| `data-empty-runs` | No change: Windows can keep clusters of an empty file. |
| `standard-information`, `standard-information-missing` | `$STANDARD_INFORMATION` is made again with the dates of `$FILE_NAME` and the security ID of the folder. |
| `file-name-invalid` | The name is removed. The entry in the index of the folder gives the name back. |
| `file-name-namespace` | The name space is set from the form of the name and the other names of the file. |
| `file-name-character` | The zero or the "/" becomes "_". |
| `object-id-invalid` | The attribute is removed. |
| `reparse-invalid` | The data length is corrected, or the attribute is removed when that is not possible. |
| `ea-chain` | `$EA_INFORMATION` is corrected when the chain of `$EA` is valid. Else both attributes are removed. |
| `attribute-list-invalid`, `attribute-list-record`, `attribute-list-entry` | The list is written again from the records of the file. |
| `extension-orphan` | The record goes back into the list of its base record, becomes a base record when it has a name, or is freed. |
| `folder-flag`, `file-name-directory-flag`, `si-flags`, `data-flags`, `reparse-flag` | The flags are set from the attributes of the file. A record that has the folder flag and no index gets an empty index, and the names of its files fill it. |
| `folder-has-data` | The unnamed `$DATA` is removed. |
| `data-missing` | The file gets an empty `$DATA`. |

## Indexes and names

An index with a finding is not corrected in place. The repair makes a new B+ tree and writes it in the old clusters when they are enough. A folder gets an entry for each file that names it. The indexes of `$Secure`, `$Reparse` and `$ObjId` get an entry for each descriptor, reparse point and object ID. The indexes of `$Quota` keep the entries that are valid. This applies to each code that starts with `index-`, `secure-si`, `secure-sd`, `reparse-entry-` or `object-id-`.

| Code | Change |
| --- | --- |
| `index-entry-stale` | A file that has no name, or only its short or its long name, gets the other name from the entry. Then the index is made again. |
| `index-duplicate-name` | The second name gets a "~n" before its extension, or is removed when both entries are for the same file. |
| `orphan-name` | The name goes back into the index of its folder. |
| `orphan-parent` | The file goes to a folder in `found.000`. The files of one lost folder stay together. |
| `parent-sequence` | The name gets the sequence number of its folder. |
| `record-no-name` | A file with data gets a name in `found.000`. A file without data is freed. |
| `file-name-dos-only` | The short name becomes the only name of the file. |
| `link-count` | The count becomes the number of names. |
| `unreachable` | One folder of a loop goes to `found.000`. |

## $Secure and $Extend

| Code | Change |
| --- | --- |
| `secure-sds-hash`, `secure-sds-mirror`, `secure-sds-entry` | The good copy of the security descriptor goes to the other place. A descriptor with two bad copies is dropped. |
| `secure-sds-missing`, `secure-sds-read` | `$SDS` is made again with one descriptor. It lets everyone do all, because the access rights of the files are lost. |
| `security-id-dangling` | The file gets the security ID of its folder. |
| `object-id-stale` | The second file with the same object ID loses it. |
| `usn-journal` | The change journal is removed. Windows makes a new one. |
| `usn-past-journal` | The USN of the file becomes 0. |

## Clusters

| Code | Change |
| --- | --- |
| `cross-link` | Each file gets its own copy of the clusters. When the volume has no space, one file is cut before them. `$MFTMirr`, `$LogFile` and `$Bitmap` go to another place, because the repair knows their contents. |
| `bitmap-free-in-use` | The bits are set. |
| `bitmap-lost` | The bits are cleared. |
| `bitmap-size`, `bitmap-read`, `bitmap-tail` | `$Bitmap` is written again from the runs of the files. |

## Findings without a change

- `compressed-unit` (only with `deep`): the data of the unit is lost, so no change can give it back.
- `boot-size`: the end of the volume is not on the drive.
- The codes of the level info.

## Design

`detail::NtfsChecker` keeps the facts of the volume in the pass: the records, the kept attributes, the runs and the names. A change goes to the record in the sector cache and to the facts, so a later step of the pass uses the new state. These rules apply:

- `write_record()` writes each record with a new update sequence number. Records 0 to 3 also go to `$MFTMirr` at the end of the pass.
- A finding of an index marks the index. `rebuild_indexes()` makes the marked indexes at the end of the pass, so an index is written one time for all its findings.
- `finish_repair()` writes the attribute lists, `$Bitmap`, the bitmap of `$MFT`, `$LogFile` and the dirty flag.
- `insert_attribute()` puts an attribute in a record with space. When no record of the file has space, it makes an extension record.
- `pause_repair()` stops the changes of a pass when the facts are too old (for example after `$MFT` became larger). The next pass then reads the volume again.

The writer (`write_ntfs()`), the editor (`VolumeWriter`) and the repair make their structures with the same functions (`src/ntfs_build.hpp`, `src/ntfs_blocks.hpp`, `src/ntfs_records.hpp`).

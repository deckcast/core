# dc_fs: consistency checks of FAT and exFAT, the finding codes

This file gives each finding code of `check_fat()` (FAT12, FAT16 and FAT32) and `check_exfat()`. The overview is in [fs-check.md](fs-check.md). The levels and the codes that all file systems share (`cross-link`, `reserved-in-use`, `bitmap-free-in-use`, `bitmap-lost`) are in [fs-check-details.md](fs-check-details.md).

For FAT, the FAT is the allocation: a cluster with a FAT value that is not 0 is in use. Thus `bitmap-free-in-use` and `bitmap-lost` compare the chains of the files with the FAT. For exFAT, they compare the chains and runs of the files with the allocation bitmap.

The passes follow fsck.fat (dosfstools) and fsck.exfat (exfatprogs). CI makes volumes with mkfs.fat and mkfs.exfat, fills them, and requires that the check and the fsck tool give the same result.

## Codes of FAT and exFAT

These codes come from the base class `FatTableChecker`.

| Code | Level | Meaning |
|---|---|---|
| `boot-size` | problem | The boot sector gives more bytes than the source has. The end of the volume is missing. |
| `boot-backup-differs` | warning | The backup boot sector (FAT32) or the backup boot region (exFAT) is not the same as the main one. |
| `boot-backup-missing` | info | The volume has no backup boot sector, or the source ends before it. |
| `fat-copies-differ` | problem | A copy of the FAT is not the same as the first FAT. |
| `fat-copy-read` | problem | A copy of the FAT cannot be read. |
| `fat-media` | warning | FAT entries 0 and 1 do not hold the media byte and the end marks. |
| `volume-dirty` | warning | The volume was not unmounted correctly (the clean shutdown bit of FAT16 and FAT32, the VolumeDirty flag of exFAT). |
| `entry-cluster-invalid` | problem | The first cluster of an entry, or its run, is not in the volume. |
| `chain-invalid` | problem | A chain goes to a FAT value that is not a cluster of the volume. |
| `chain-free` | problem | A chain goes to a cluster that the FAT gives as free. |
| `chain-bad` | problem | A chain has a cluster that the FAT marks as bad. |
| `chain-loop` | problem | A chain comes back to one of its clusters. |
| `chain-short` | problem | A chain has less bytes than the size of its file. The end of the file is missing. |
| `chain-long` | warning | A chain has more clusters than the size of its file needs. The space is lost until a repair. |
| `folder-no-cluster` | problem | A folder has no first cluster. |
| `folder-loop` | problem | A folder entry points to a folder that the check already read: a second link to a folder, or a loop of folders. |
| `folder-read` | problem | The clusters of a folder cannot be read. |
| `folder-size` | warning | A FAT folder has a size that is not 0 or more than 65536 records. An exFAT folder has a data length that is not a whole number of clusters, or is larger than 256 MiB. |
| `name-duplicate` | problem | Two entries of a folder have the same name (FAT ignores the case of the letters, exFAT uses its up-case table). |
| `label-duplicate` | warning | The root folder has more than one volume label. |
| `date-invalid` | info | Forensic: a date or a time has a month, a day, an hour, a minute or a second that is not possible. A tool can have written it. |

## Codes of FAT12, FAT16 and FAT32

| Code | Level | Meaning |
|---|---|---|
| `boot-signature` | warning | The boot sector does not end with 55h AAh. |
| `boot-media` | warning | The media byte of the boot sector is not a valid value. |
| `fsinfo-invalid` | warning | The FSInfo sector of FAT32 does not have its three signatures. |
| `fsinfo-free-count` | warning | The free count of FSInfo is not the number of free clusters in the FAT. |
| `fsinfo-next-free` | warning | The next free cluster of FSInfo is not in the volume. |
| `volume-io-errors` | warning | The hard error bit of FAT entry 1 is set: the system found a read or write error. |
| `fat-entry-invalid` | problem | A FAT entry has a value that is not free, an end mark, bad or a cluster of the volume. |
| `dot-entry` | problem | A folder has no "." or ".." record in its first two records, or the record points to the wrong cluster. |
| `dot-in-root` | warning | The root folder has a "." or ".." record. |
| `label-place` | warning | A folder that is not the root folder has a volume label record. |
| `name-short-invalid` | warning | A short name has characters that FAT does not permit, for example lower-case letters. |
| `lfn-checksum` | warning | The long name records have a checksum that does not agree with the short name. Windows then shows the short name. |
| `lfn-sequence` | warning | The long name records of a name are not in sequence. |
| `lfn-orphan` | warning | Long name records have no short record that they belong to. |

## Codes of exFAT

| Code | Level | Meaning |
|---|---|---|
| `boot-checksum` | problem | The checksum sector of the main boot region does not agree with sectors 0 to 10. |
| `boot-backup-invalid` | warning | The checksum sector of the backup boot region does not agree with its sectors. |
| `boot-extended-signature` | warning | An extended boot sector does not end with its signature. |
| `media-failure` | warning | The MediaFailure flag is set: the system found a read or write error. |
| `texfat` | info | The volume has two FATs (TexFAT). The check reads the first FAT. |
| `percent-in-use` | info | The percent in use of the boot sector is not the percent of the allocation bitmap. |
| `bitmap-missing` | problem | The root folder has no usable allocation bitmap entry. The cluster check does not run. |
| `bitmap-size` | problem | The allocation bitmap has less bits than the volume has clusters. |
| `bitmap-read` | problem | The allocation bitmap cannot be read. |
| `upcase-missing` | problem | The root folder has no up-case table entry. The name hashes are not checked. |
| `upcase-size` | problem | The up-case table has a length of 0, more than 128 KiB, or more than its chain. |
| `upcase-read` | problem | The up-case table cannot be read. |
| `upcase-checksum` | problem | The checksum of the up-case table does not agree with its entry. |
| `label-invalid` | warning | The volume label entry gives more than 11 characters. |
| `set-invalid` | problem | An entry set has a wrong count of secondary entries, no Stream Extension entry, or File Name entries that do not hold the name. |
| `set-checksum` | problem | The checksum of an entry set does not agree with its entries. Windows does not show the file. |
| `name-hash` | problem | The name hash of the Stream Extension entry does not agree with the name. Windows cannot find the file by its name. |
| `stream-sizes` | problem | The valid data length is larger than the data length. |
| `stream-no-allocation` | warning | An entry has clusters, but its AllocationPossible flag is not set. |
| `entry-place` | warning | A folder that is not the root folder has a bitmap, up-case table or label entry. |
| `entry-orphan` | warning | A secondary entry has no primary entry before it. |
| `entry-unknown` | warning | An entry has a critical type that the check does not know. |

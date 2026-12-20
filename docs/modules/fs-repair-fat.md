# dc_fs: repair of FAT and exFAT volumes

This file gives the change that the repair makes for each finding code of the FAT and exFAT checkers. The overview is in [fs-repair.md](fs-repair.md). The codes are in [fs-check-fat.md](fs-check-fat.md). The changes follow fsck.fat -a (dosfstools) and fsck.exfat -y (exfatprogs).

## Both file systems

| Code | Change |
| --- | --- |
| `chain-free` | The free cluster that the chain reaches becomes the end of the chain. |
| `chain-invalid` | The cluster with the link that is not valid becomes the end of the chain. |
| `chain-bad` | The cluster before the bad cluster becomes the end of the chain. When the first cluster is bad, a file gets no cluster and size 0, and the entry of a folder is deleted. |
| `chain-loop` | The link that closes the loop becomes the end of the chain. |
| `chain-short` | The size of the file becomes the bytes of its chain. |
| `chain-long` | The clusters after the end of the file are freed. A folder (exFAT) takes the size of its chain. |
| `entry-cluster-invalid`, `folder-no-cluster` | A file gets no cluster and size 0. The entry of a folder is deleted. |
| `folder-loop` | The entry of the second link to the folder is deleted. |
| `cross-link`, `reserved-in-use` | The chain of one owner ends before its first shared cluster, so the clusters stay with the other owner. A file is cut before a folder. A run without a FAT chain (exFAT) gets a smaller size. |
| `bitmap-lost` | The clusters are freed (FAT: the entries become 0; exFAT: the bits become 0). fsck.fat does the same without `-f`. |
| `fat-media` | FAT entries 0 and 1 get their values again. |
| `volume-dirty` | The dirty flag is cleared. |
| `name-duplicate` | The second entry gets a new name. FAT: a short name FSCKnnnn.REN, and its long name records are deleted. exFAT: the end of the name becomes "~n", with the same length. |

## FAT12, FAT16 and FAT32

| Code | Change |
| --- | --- |
| `fat-copies-differ` | FAT 1 is written to each other copy, as fsck.fat -a does. |
| `fat-entry-invalid` | The entry is freed. No chain uses it: the walk ended each chain that reached it. |
| `lfn-orphan`, `lfn-sequence`, `lfn-checksum` | The long name records are deleted. The file keeps its short name. |
| `dot-entry` | The cluster of the "." or ".." record is set. A record in the wrong place or a missing record is not changed. |
| `dot-in-root`, `label-place`, `label-duplicate` | The record is deleted. |
| `folder-size` | The size of the folder becomes 0. |
| `boot-backup-differs` | The boot sector is written to the backup boot sector. |
| `fsinfo-free-count` | FSInfo gets the free count of the FAT after the repair. |
| `fsinfo-next-free` | The next free cluster of FSInfo becomes unknown (FFFFFFFFh). |
| `volume-io-errors` | The hard error bit of FAT entry 1 is cleared. |

## exFAT

| Code | Change |
| --- | --- |
| `boot-checksum` | A valid backup boot region is written to the main boot region, and the pass stops so that the next pass reads the volume again. Without a valid backup, the checksum sector is written again. |
| `boot-backup-differs`, `boot-backup-invalid` | The main boot region is written to the backup boot region. |
| `set-checksum` | The set checksum is written again. |
| `name-hash` | The name hash is written again. |
| `stream-sizes` | The valid data length becomes the data length. |
| `stream-no-allocation` | The AllocationPossible flag is set. |
| `folder-size` | Both lengths of the folder become the bytes of its clusters. |
| `set-invalid` | The entry set (or the File entry alone) is deleted. Its clusters are freed in the next pass. |
| `entry-orphan`, `entry-place`, `label-duplicate` | The entry is deleted. |
| `bitmap-free-in-use` | The bits of the clusters in use are set. |
| `upcase-checksum` | The entry gets the checksum of the up-case table. |
| `percent-in-use` | When the repair changes the bitmap, the boot sector gets the new percent. |

## Not repaired

These findings stay in the report after a repair: `boot-size`, `boot-media`, `boot-signature`, `boot-extended-signature`, `fsinfo-invalid`, `fat-copy-read`, `folder-read`, `name-short-invalid`, `date-invalid`, `media-failure`, `entry-unknown`, `label-invalid`, `bitmap-missing`, `bitmap-size`, `bitmap-read`, `upcase-missing`, `upcase-size`, `upcase-read`, and a missing "." or ".." record.

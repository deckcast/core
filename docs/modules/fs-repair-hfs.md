# dc_fs: repair of HFS+ and HFSX volumes

This file gives the change that the repair makes for each finding code of the HFS+ checker. The overview is in [fs-repair.md](fs-repair.md). The codes are in [fs-check-hfs.md](fs-check-hfs.md). The changes follow `fsck_hfs -y` (hfsprogs on Linux, and macOS). The repair does not change HFS (Mac OS Standard) volumes.

The repair refuses a volume whose journal has transactions that are not on the volume (`journal-needs-recovery`): mount the volume in macOS once, or let fsck_hfs replay the journal, before the repair.

## B-trees

The repair keeps a copy of each leaf record of the extents overflow, catalog and attributes B-trees. A change to one field of a record writes the field in its node. A change that adds or removes records, or a B-tree that is not valid, makes the repair write the whole B-tree again from its leaf records at the end of the pass, as fsck_hfs rebuilds a tree. The new tree has full leaf nodes and index nodes, a header node with the correct counts, links and key length, a node map with the correct bits, and free nodes of zeros.

| Code | Change |
| --- | --- |
| `btree-header`, `btree-node`, `btree-order`, `btree-links`, `btree-record-count`, `btree-map`, `btree-map-lost`, `btree-free-count`, `btree-free-node-data` | The B-tree is written again. A node that the walk cannot read loses its records: then the pass only writes the trees again and marks blocks in use, and the next pass checks the rest. |
| `name-duplicate`, `key-duplicate` | The B-tree is written again with the first of the two records. |
| `catalog-key`, `catalog-record`, `extent-record`, `xattr-record` | The record is removed and the B-tree is written again. |
| `record-length` | The bytes after the end of the file, folder or thread record are removed, and the catalog is written again. |
| `xattr-orphan`, `extent-orphan` | The attribute or the extents record is removed. |

## Volume header

| Code | Change |
| --- | --- |
| `header-version` | The version becomes 4 (HFS+) or 5 (HFSX). |
| `header-field` | A clump size that is not valid becomes the default clump size, or the clump size of the header node of its B-tree. The missing encodings are added to the encodings bitmap. A next allocation block that is not on the volume becomes 0. |
| `backup-header-field` | The creation date, the default clump sizes and the allocation file come from the backup volume header. |
| `backup-header-differs` | The volume header is written to the backup volume header. |
| `volume-dirty`, `volume-errors` | The volume is marked as unmounted correctly, and the mark of errors is cleared. |
| `volume-file-count`, `volume-folder-count`, `volume-free-count` | The volume header gets the counts of the catalog and of the allocation file after the repair. |
| `next-catalog-id` | The next catalog node ID becomes one more than the largest ID in the catalog. |

## Forks and blocks

| Code | Change |
| --- | --- |
| `fork-extents` | Extents after an empty extent are removed, and the start block of an empty extent becomes 0. The block count of the fork becomes the blocks that its extents hold. |
| `block-invalid` | The fork is cut before the first extent that is not in the volume. |
| `fork-size` | The size of the fork becomes the bytes of its blocks. |
| `cross-link`, `reserved-in-use` | The whole extent of one file is copied to free blocks, and the extent names the copy. Each file then has its own blocks. With no free space, the fork is cut at the extent. A special file keeps its blocks. |
| `bitmap-free-in-use` | The bits of the blocks are set in the allocation file. |
| `bitmap-lost` | The bits of the blocks are cleared. |

## Catalog records

| Code | Change |
| --- | --- |
| `folder-valence`, `folder-count` | The folder gets the number of its items or subfolders. |
| `thread-missing`, `thread-invalid` | A new thread record gives the parent and the name of the record. |
| `thread-orphan` | The thread record is removed. |
| `parent-missing`, `unreachable` | The record gets a new key in the folder "lost+found" of the root, with its name or "#ID", and a new thread. The repair makes "lost+found" when the volume has none. For a loop of folders, the folder with the lowest ID moves. |
| `root-locked` | The name lock of the root folder is cleared. |
| `file-type` | The file type of the BSD mode becomes a regular file or a folder. The permissions stay. |
| `catalog-reserved` | The reserved flags of the folder record are cleared. |
| `link-chain-flag` | The hard link chain flag of the file or folder is cleared. |
| `file-link-count` | The link count of the file becomes 1. |
| `hard-link-count` | The link count of the inode becomes the number of hard links that name it. |
| `xattr-flags` | The attribute flags and the security flags of the record agree with the attributes file. |

## Not repaired

The repair does not change these findings: `boot-size`, `btree-read`, `root-invalid`, `cnid-duplicate`, `cnid-invalid`, `hard-link-target`, `journal-invalid`, `journal-needs-recovery` and `bitmap-read`. The repair report then gives the volume as not repaired.

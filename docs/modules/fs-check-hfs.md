# dc_fs: consistency checks of HFS, HFS+ and HFSX, the finding codes

This file gives each finding code of `check_hfsplus()` (HFS+ and HFSX) and `check_hfs()` (HFS, the Mac OS Standard format). The overview is in [fs-check.md](fs-check.md). The levels and the codes that all file systems share (`cross-link`, `reserved-in-use`, `bitmap-free-in-use`, `bitmap-lost`) are in [fs-check-details.md](fs-check-details.md). For HFS and HFS+, these codes compare the forks of all files with the volume bitmap (HFS) or the allocation file (HFS+), in allocation blocks. A file that uses the same blocks two times is a `cross-link` too. The repair of HFS+ volumes is in [fs-repair-hfs.md](fs-repair-hfs.md).

The phases follow fsck_hfs: the volume header, the extents overflow file, the catalog file, the multi-linked files (HFS+), the catalog hierarchy, the extended attributes file (HFS+), the volume bitmap and the volume information. The check does not replay the journal. For an HFS wrapper with an HFS+ volume in it, `check_hfs()` checks the HFS+ volume.

HFS+ sorts names without the case of letters. The check folds the letters of Latin-1, Greek and Cyrillic. For two names with other letters that have a case, it does not report the order, so that it does not give a false finding.

## Volume header

| Code | Level | Meaning |
|---|---|---|
| `boot-size` | problem | The volume header gives more bytes than the source has. The end of the volume is missing. |
| `header-version` | warning | The version is not 4 (HFS+) or 5 (HFSX). |
| `header-field` | warning | A clump size is more than a quarter of the volume or is not a multiple of the block size, a default clump size is 0, the next allocation block is not on the volume, or the encodings bitmap does not have the text encoding (below 64) of a name. fsck_hfs repairs these fields. |
| `backup-header-field` | warning | The volume header and the backup volume header give a different creation date, default clump sizes or allocation file. These fields change only when the volume is formatted or resized. The check uses the values of the backup. |
| `volume-dirty` | warning | The volume was not unmounted correctly. |
| `volume-errors` | warning | The system found errors on the volume (the inconsistent bit). |
| `backup-header-differs` | warning | The backup volume header (or master directory block) does not give the signature, the block size, the blocks or the first catalog extent of the main one. |
| `backup-header-missing` | info | The source ends before the backup volume header, or HFS has none. |
| `journal-invalid` | problem | The journal info block or the journal header cannot be read, or the header has no JNLx magic number. |
| `journal-needs-recovery` | warning | The journal has transactions that are not written to the volume. A mount or fsck_hfs writes them. |
| `journal-external` | info | The journal is on another device. |

## B-trees (extents overflow, catalog, attributes)

| Code | Level | Meaning |
|---|---|---|
| `btree-read` | problem | The B-tree file cannot be read, or is larger than the limit of the check. |
| `btree-header` | problem | The header node is not valid: node size, node count (it must agree with the size of the file), largest key length (516 for the catalog, 10 for the extents overflow file and 266 for the attributes file), depth, root, B-tree type, reserved fields, or the offsets of its three records. |
| `btree-node` | problem | A node has a kind, a height or a record count that its place in the tree does not allow, or record offsets or key lengths that are not valid. |
| `btree-order` | problem | The keys of the leaf records are not in order, or an index key is after the first key of its child. |
| `name-duplicate` | problem | Two catalog records have the same parent and name. |
| `key-duplicate` | problem | Two records of the extents or attributes tree have the same key. |
| `btree-links` | problem | The sibling links of a level do not name the nodes beside each node, the first or last leaf of the header is wrong, or the tree reaches a node two times. |
| `btree-record-count` | warning | The header gives a leaf record count that is not the count in the tree. |
| `btree-map` | problem | The node map gives a node in use as free, or the map is too small or its chain is broken. |
| `btree-map-lost` | warning | The node map gives nodes as used that the tree does not use. |
| `btree-free-count` | warning | The header gives a free node count that is not the count of the map. |
| `btree-free-node-data` | info | Free nodes are not erased. Forensic: they can hold records of deleted files. |

## Catalog and forks

| Code | Level | Meaning |
|---|---|---|
| `catalog-key` | problem | A catalog key is not valid (a name that is too long). |
| `catalog-record` | problem | A catalog record has a type that is not valid or is too short. |
| `record-length` | warning | A file record does not have 248 bytes of data, a folder record does not have 88, or a thread record has more bytes than its name needs. |
| `file-type` | warning | A BSD mode that is not 0 gives a file type that is not valid for the record: a folder must be a folder, and a file must be a regular file, a symbolic link, a device, a FIFO or a socket. |
| `catalog-reserved` | warning | A folder record has flags that have no use for a folder. |
| `root-locked` | warning | The name of the root folder is locked (the Finder flags). |
| `extent-record` | problem | An extents overflow record is too short or has a fork type that is not valid. |
| `fork-extents` | problem | The extents of a fork do not hold the blocks that it gives, an overflow record does not start where the extents before it end, or an empty extent has a start block or comes before a used extent. The fork ends at the first empty extent, as in fsck_hfs. |
| `fork-size` | problem | A fork has more bytes than its blocks hold (HFS: or a physical length that is not a whole number of blocks). The end of the file is missing. |
| `block-invalid` | problem | An extent is not in the volume. |
| `extent-orphan` | warning | The extents overflow file has extents of a fork that no catalog record has. |
| `bad-blocks` | info | The bad block file has blocks. |

## Catalog hierarchy and hard links

| Code | Level | Meaning |
|---|---|---|
| `root-invalid` | problem | The catalog has no root folder record (ID 2 in folder 1). |
| `cnid-duplicate` | problem | Two records or two threads have the same catalog node ID. |
| `cnid-invalid` | problem | A record has a reserved catalog node ID (below 16). |
| `next-catalog-id` | problem | A catalog node ID is not below the next free ID of the volume header. |
| `thread-missing` | problem | A record has no thread record (HFS: folders, and files with the thread flag). |
| `thread-invalid` | problem | A thread record does not give the parent and the name of its record, or is not valid. |
| `thread-orphan` | problem | A thread record has no file or folder record. |
| `parent-missing` | problem | The parent of a record is not a folder of the catalog. |
| `unreachable` | problem | No path of folders from the root reaches a folder: a loop of folders. |
| `folder-valence` | warning | A folder gives a number of items that is not the number in the catalog. |
| `folder-count` | warning | An HFSX folder gives a number of subfolders that is not the number in the catalog. |
| `root-counts` | warning | HFS: the master directory block gives counts of the root folder that are not the counts in the catalog. |
| `volume-file-count` | warning | The volume header gives a file count that is not the count of the catalog. |
| `volume-folder-count` | warning | The volume header gives a folder count that is not the count of the catalog. |
| `volume-free-count` | warning | The volume header gives a free block count that is not the count of the bitmap. |
| `hard-link-target` | problem | A hard link names an inode that is not in the private folder. |
| `hard-link-count` | warning | The link count of an inode in the private folder is not the number of hard links that name it. |
| `file-link-count` | warning | An ordinary file (not a hard link, an inode or a device) gives more than one link. |
| `link-chain-flag` | warning | A file or folder that is not a hard link or an inode has the hard link chain flag. |
| `xattr-flags` | warning | A record has the attributes flag or the security flag, but the attributes file has no attribute or access control list for it, or the other way around. |
| `xattr-record` | problem | An attribute record is not valid, or an extents record does not follow its fork record. |
| `xattr-orphan` | warning | An attribute belongs to a catalog node ID that has no record. |
| `bitmap-read` | problem | The volume bitmap or the allocation file cannot be read, or is too small. |

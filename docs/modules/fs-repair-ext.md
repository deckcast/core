# dc_fs: repair of ext2, ext3 and ext4 volumes

This file gives the change that the repair makes for each finding code of the ext checker. The overview is in [fs-repair.md](fs-repair.md). The codes are in [fs-check-ext.md](fs-check-ext.md). The changes follow `e2fsck -y` (e2fsprogs).

The repair refuses a volume whose journal has changes that are not on the volume (`journal-needs-recovery`): mount the volume once, or let e2fsck replay the journal, before the repair. It also refuses a volume with incompatible features that it does not know.

## Superblock, groups and bitmaps

| Code | Change |
| --- | --- |
| `super-checksum`, `group-checksum`, `bitmap-checksum` | The checksum is set again. |
| `volume-dirty`, `volume-errors` | The state of the volume becomes clean. |
| `orphan-list` | The orphan list of the superblock is cleared. The inodes that were on it then have no links, and pass 4 frees them. |
| `bitmap-free-in-use` | The bits of the blocks are set. |
| `bitmap-lost` | The bits of the blocks are cleared. |
| `bitmap-padding` | The bitmap block is written again with the bits after the group set. |
| `inode-bitmap-lost` | The bits of the inodes are cleared. |
| `group-free-count`, `group-dir-count` | The group descriptor gets the counts of the bitmaps after the repair. |
| `super-free-count` | When the repair makes other changes, the superblock gets the free counts of the bitmaps, as e2fsck does. |
| `cross-link`, `reserved-in-use` | The blocks of one inode are copied to free blocks, and its extent, extent index or block pointer names the copy. Each inode then has its own blocks, as e2fsck (pass 1B) clones them. A structure of the volume and an extended attribute block keep their blocks. |

## Inodes

| Code | Change |
| --- | --- |
| `inode-checksum`, `extent-checksum`, `xattr-checksum`, `dir-checksum` | The checksum is set again. |
| `inode-mode` | The inode is cleared: its link count becomes 0, it gets a delete time and its bit in the inode bitmap is cleared. Pass 5 frees its blocks in the next pass. |
| `extent-header` | An extent without blocks, or an index whose block is not a valid node, is removed. A root that is not valid clears the inode. |
| `extent-order`, `block-invalid` | The extent, the index or the block pointer is removed. An extended attribute block that is not in the volume is removed from the inode. |
| `xattr-block` | The block is removed from each inode that names it. |
| `xattr-refcount` | The count of users of the block becomes the number of inodes that name it. |
| `inode-blocks` | `i_blocks` becomes the blocks that the inode uses. |
| `inode-extra-size` | The extra size becomes 32 bytes (or the space of the inode after 128 bytes). |
| `inode-faddr` | The fragment address becomes 0. |
| `file-size` | The size of the file becomes the end of its last written block. |
| `dir-size` | The size of the folder becomes the bytes of its blocks. |
| `resize-inode` | Inode 7 is written again as mke2fs writes it: a new double indirect block that lists the reserved GDT blocks, and each reserved block lists its copies. |
| `quota-inode` | The inode is cleared. Its blocks are then free. |
| `inode-orphan-dtime`, `inode-zero-dtime`, `inode-dtime` | The delete time becomes 0 for an inode with links, or the time of the repair for an inode without links. |
| `inode-free-links` | The inode is cleared. |

## Folders

| Code | Change |
| --- | --- |
| `dir-entry` | The entries from the entry with a length that is not valid to the end of the block become one unused entry. The files of the removed names go to lost+found in a later pass. |
| `dot-entry` | The "." entry gets the folder, and the ".." entry gets the parent. |
| `dir-entry-name` | A "." or ".." entry that is not at the start is removed. The characters "/" and NUL of a name become ".". |
| `dir-entry-inode`, `dir-entry-dangling`, `dir-hard-link` | The entry is removed: it gets the inode 0, which the system skips. |
| `inode-bitmap-free-in-use` | The bit of the inode is set. The next pass reads the inode. |
| `inode-uninit` | The count of unused inodes of the group becomes smaller, so that the next pass reads the inode. |
| `dir-entry-type` | The entry gets the file type of its inode. |
| `name-duplicate` | The end of the second name becomes "~n", with the same length, and the first free n. |
| `htree-invalid`, `htree-hash` | The index of the folder is removed (the index flag of the inode is cleared). The system then reads the entries of the folder in order. With metadata checksums, each index block gets the tail of a block of entries. A rename in a hashed folder also removes its index. |

## Connections and link counts

| Code | Change |
| --- | --- |
| `unreachable` | The first folder of the cut-off branch gets an entry "#N" in lost+found, and its ".." names lost+found. A folder that closes a loop first loses its old entry. |
| `unattached` | The file gets an entry "#N" in lost+found. |
| `inode-unlinked` | An inode that no folder names is cleared. An inode that folders name gets the link count of its entries. |
| `link-count` | The link count becomes the number of entries that name the inode. |

The repair connects inodes only to a lost+found folder in the root with free space in its blocks; mke2fs makes it with free blocks. It does not make lost+found.

## Not repaired

The repair does not change these findings: `boot-size`, `group-location`, `bitmap-read`, `inode-table-read`, `block-read`, `extent-read`, `dir-read`, `root-invalid`, `journal-invalid` and `feature-unknown`. The repair report then gives the volume as not repaired.

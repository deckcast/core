# dc_fs: consistency checks of ext2, ext3 and ext4, the finding codes

This file gives each finding code of `check_ext()`. The overview is in [fs-check.md](fs-check.md). The levels and the codes that all file systems share (`cross-link`, `reserved-in-use`, `bitmap-free-in-use`, `bitmap-lost`) are in [fs-check-details.md](fs-check-details.md). For ext, `bitmap-free-in-use` and `bitmap-lost` compare the blocks of the inodes with the block bitmaps of the groups.

The passes follow e2fsck (e2fsprogs). The check does not replay the journal and does not write. The repair of each code is in [fs-repair-ext.md](fs-repair-ext.md). CI makes volumes with mke2fs, fills them with the ext4 driver of Linux, damages copies with debugfs, and requires that the check and `e2fsck -fn` give the same result (`tools/ext_fsck_check.py`).

The check refuses volumes with the `bigalloc` or `meta_bg` features (unsupported).

## Superblock and groups

| Code | Level | Meaning |
|---|---|---|
| `super-checksum` | problem | The checksum of the superblock (metadata_csum) does not agree with it. |
| `boot-size` | problem | The superblock gives more blocks than the source has. The end of the volume is missing. |
| `volume-dirty` | warning | The state of the volume is not clean: it was not unmounted correctly. |
| `volume-errors` | warning | The state of the volume has errors: the system found errors on the volume. |
| `journal-needs-recovery` | warning | The journal has changes that are not written to the volume. A mount or e2fsck writes them. |
| `journal-invalid` | problem | The volume has a journal, but inode 8 has no blocks, or the journal superblock cannot be read or has no jbd2 magic number. |
| `feature-unknown` | warning | The volume has incompatible features that the check does not know. |
| `group-checksum` | problem | The checksum of a group descriptor does not agree with it. |
| `group-location` | problem | A group has a block bitmap, an inode bitmap or an inode table outside its group (outside the volume with flex_bg). |
| `bitmap-read` | problem | A block bitmap or an inode bitmap cannot be read. |
| `bitmap-checksum` | problem | The checksum of a bitmap in its group descriptor does not agree with the bitmap. |
| `bitmap-padding` | warning | A bitmap block has clear bits after the last block or inode of its group. mke2fs sets them. |
| `inode-bitmap-lost` | warning | The inode bitmap marks inodes in the part of the inode table of a group that is not initialized (`bg_itable_unused`). |
| `group-free-count` | warning | A group descriptor gives free counts that are not the counts of its bitmaps. |
| `group-dir-count` | warning | A group descriptor gives a folder count that is not the number of folders in the group. |
| `super-free-count` | info | The superblock gives free counts that are not the counts of the bitmaps. The system updates these counts at the unmount. |

## Inodes (pass 1)

| Code | Level | Meaning |
|---|---|---|
| `inode-table-read` | problem | The inode table of a group cannot be read. |
| `inode-checksum` | problem | The checksum of an inode does not agree with it. |
| `inode-unlinked` | problem | The inode bitmap gives an inode as used, but its link count is 0 and it is not on the orphan list. |
| `inode-mode` | problem | The mode of an inode has no valid file type. |
| `root-invalid` | problem | Inode 2 (the root folder) is not a folder. |
| `inode-extra-size` | problem | The extra size of an inode goes past the end of the inode. |
| `inode-faddr` | warning | An inode has a fragment address. Linux does not use it, and e2fsck asks for 0. |
| `file-size` | problem | The size of a file ends before its last written block, or is larger than the largest file of its block map. |
| `resize-inode` | problem | The resize inode (inode 7) does not list the reserved GDT blocks: the double indirect block, each reserved block at its place and its copies. |
| `quota-inode` | warning | Inode 3 or 4 is a quota inode that the volume does not use, but it has links or blocks. |
| `inode-orphan-dtime` | warning | The delete time of an inode is an inode number: it was a link of an orphan list that is lost. |
| `inode-zero-dtime` | warning | An inode is free, has a mode and no links, but has no delete time. |
| `inode-dtime` | warning | An inode is in use, but has a delete time. |
| `inode-free-links` | warning | The inode bitmap gives an inode as free and no folder names it, but it has links. e2fsck reads it as in use. |
| `inode-blocks` | warning | `i_blocks` is not the number of blocks that the inode uses. |
| `orphan-list` | problem | The orphan list names an inode that is not valid, or names an inode two times. |
| `orphan-pending` | info | Inodes are on the orphan list: they were deleted or cut while open. The next mount finishes that. |
| `block-invalid` | problem | An extent, an extent index, a block pointer or an extended attribute block is not in the volume. |
| `block-read` | problem | An indirect block cannot be read. |
| `extent-header` | problem | A node of an extent tree has a header that is not valid, or an extent has no blocks. |
| `extent-order` | problem | The extents of an inode are not in the order of their logical blocks. |
| `extent-read` | problem | A block of an extent tree cannot be read. |
| `extent-checksum` | problem | The checksum of an extent tree block does not agree with it. |
| `dir-size` | problem | The size of a folder is not the number of its blocks. |
| `xattr-block` | problem | An extended attribute block cannot be read, or does not start with EA020000h. |
| `xattr-checksum` | problem | The checksum of an extended attribute block does not agree with it. |
| `xattr-refcount` | warning | The reference count of an extended attribute block is not the number of inodes that name it. |

## Folders (pass 2)

| Code | Level | Meaning |
|---|---|---|
| `dir-read` | problem | A block of a folder cannot be read. |
| `dir-checksum` | problem | The checksum of a folder block does not agree with it. |
| `dir-entry` | problem | A folder entry has a length that is not valid. |
| `dot-entry` | problem | A folder does not start with "." and "..", has no first block, or its ".." entry does not name its parent. |
| `dir-entry-name` | problem or warning | A problem: a "." or ".." entry is not at the start of the folder. A warning: a name is empty or has a "/" or a 0 byte. |
| `dir-entry-inode` | problem | An entry names an inode number that is not valid. |
| `dir-entry-dangling` | problem | An entry names an inode that is not in use. |
| `inode-bitmap-free-in-use` | problem | An entry names an inode that is in use, but the inode bitmap gives it as free. A new file can overwrite it. |
| `inode-uninit` | problem | An entry names an inode in the part of the inode table of its group that is not initialized: the count of unused inodes of the group is wrong. |
| `dir-entry-type` | warning | The file type of an entry is not the type of its inode. |
| `name-duplicate` | problem | Two entries of a folder have the same name. |
| `dir-hard-link` | problem | A folder is in two folders. |
| `htree-invalid` | problem | The htree index of a hashed folder is not valid: the root, a count or limit, the order of the hashes, a block that the index names twice or that the folder does not have, or a block of names that the index does not name. |
| `htree-hash` | problem | A name of a hashed folder is not in the leaf block of its hash. The system cannot find it by name. The hash is the legacy, half MD4 or TEA hash of the folder, with the seed of the superblock. |

## Connections and link counts (passes 3 and 4)

| Code | Level | Meaning |
|---|---|---|
| `unreachable` | problem | No path of folders from the root reaches a folder. |
| `unattached` | problem | An inode is in use, but no folder names it. e2fsck puts it in lost+found. |
| `link-count` | problem or warning | The link count of an inode is not the number of entries that name it. A problem when it is lower: a delete of one name frees the inode while other names point to it. |

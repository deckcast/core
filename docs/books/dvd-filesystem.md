# DVD: file system

This document describes the file system of a DVD: UDF 1.02 with an ISO 9660 file system for older computers. The two together have the name *UDF bridge*.

DeckCast wrote this document. It is not a book of the DVD Forum. The sources are in section 8.

## 1 Conventions

- A sector and a logical block have 2048 bytes.
- **UDF numbers have the least significant byte first.** This is different from the other DVD documents.
- ISO 9660 has many of its numbers in both byte orders.
- Positions start at 0.

## 2 Layout

![The layout of a UDF bridge disc](images/dvd-file-system-layout.svg)

| Sector | Contents |
| --- | --- |
| 0 to 15 | Zeros |
| 16 and more | ISO 9660 volume descriptors |
| after them | `BEA01`, `NSR02`, `TEA01`: the UDF recognition sequence |
| 32 and more | UDF volume descriptor sequence |
| after it | Copy of the sequence |
| 256 | Anchor |
| 257 and more | UDF partition: file set, folders, file entries, files |
| Last sector *N* | Second anchor |

- Both file systems point to the same sectors for the data of a file.
- Only the recognition sequence at 16 and the anchor at 256 have a fixed position. A reader finds all other parts from the pointers.
- UDF requires an anchor in a minimum of two of these sectors: 256, *N* − 256 and *N*.

## 3 Basic structures

### 3.1 Descriptor tag

Each descriptor starts with a 16-byte tag.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 2 | Identifier |
| 2 | 2 | Descriptor version: 2 |
| 4 | 1 | Checksum: the sum of the other 15 tag bytes |
| 6 | 2 | Serial number |
| 8 | 2 | CRC-16 of the bytes after the tag. Polynomial 1021h, start value 0 |
| 10 | 2 | The number of bytes in the CRC |
| 12 | 4 | The sector of this descriptor. In the partition: the block in the partition |

| Identifier | Descriptor |
| --- | --- |
| 1 | Primary volume |
| 2 | Anchor |
| 4 | Implementation use volume |
| 5 | Partition |
| 6 | Logical volume |
| 7 | Unallocated space |
| 8 | Terminating |
| 9 | Logical volume integrity |
| 256 | File set |
| 257 | File identifier |
| 261 | File entry |

### 3.2 Addresses

| Structure | Bytes | Contents |
| --- | --- | --- |
| Extent | 8 | Length in bytes, sector |
| Short allocation descriptor | 8 | Length in bytes, block in the same partition |
| Long allocation descriptor | 16 | Length in bytes, block, partition number (2 bytes), 6 bytes for the program |

The two high bits of the length of an allocation descriptor give its type. 0 = recorded.

### 3.3 Text

A string starts with a compression byte: 8 = one byte for each character, 16 = two bytes for each character with the most significant byte first. A string in a field of constant length has its length in the last byte of the field.

## 4 UDF volume

![How a reader finds a file](images/dvd-file-system-path.svg)

A reader does these steps:

1. Read sector 256. The anchor has the extent of the volume descriptor sequence at byte 16, and the extent of the copy at byte 24.
2. Read the sequence until the terminating descriptor.
3. In the partition descriptor, read the first sector of the partition at byte 188 and its length at byte 192.
4. In the logical volume descriptor, read the block size at byte 212, the UDF version in the domain identifier at byte 216, and the address of the file set at byte 248.
5. In the file set descriptor, read the address of the root folder at byte 400.

The version is `0102h` for UDF 1.02. The domain identifier is `*OSTA UDF Compliant`.

### 4.1 Rules of UDF 1.02

| Item | Rule |
| --- | --- |
| Volume descriptor sequence and its copy | A minimum of 16 sectors each |
| Primary volume, partition and logical volume descriptors | One of each on a DVD-ROM |
| Unallocated space descriptor | One, also when no space is free |
| Logical volume integrity descriptor | Necessary |
| Partition map | Type 1 only |
| Name of the logical volume | Must not be empty. Give each different disc a different name |
| File entry | Not larger than one block |
| File identifier | Not larger than one block |
| Name of a file | 255 bytes maximum |
| Path | 1023 bytes maximum |
| One extent | 2³⁰ − 2048 bytes maximum |
| Allocation descriptors | Short and long only |

UDF 2.00 and later versions use `NSR03` and descriptor version 3. A DVD-Video disc must not use them.

### 4.2 Logical volume integrity

The descriptor has a free space table and a size table, with one 4-byte number for each partition. On a DVD-ROM, the free space is 0. The program data follows the tables:

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 32 | Identifier of the program that wrote the disc |
| 32 | 4 | The number of files |
| 36 | 4 | The number of folders, with the root folder |
| 40 | 2 | The minimum UDF version to read the disc |
| 42 | 2 | The minimum UDF version to write the disc |
| 44 | 2 | The maximum UDF version of the programs that wrote the disc |

## 5 Files and folders

### 5.1 File entry

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 16 | Tag, identifier 261 |
| 16 | 20 | ICB tag. Byte 11 of it is the type: 4 = folder, 5 = file. The low 3 bits of its byte 18 give the type of the allocation descriptors: 0 = short, 1 = long |
| 36 | 4 | Owner |
| 40 | 4 | Group |
| 44 | 4 | Permissions |
| 48 | 2 | The number of links |
| 56 | 8 | The size of the file in bytes |
| 64 | 8 | The number of recorded blocks |
| 72 | 12 | Time of the last access |
| 84 | 12 | Time of the last change |
| 96 | 12 | Time of the last change of the attributes |
| 160 | 8 | Unique number |
| 168 | 4 | The length *E* of the extended attributes |
| 172 | 4 | The length of the allocation descriptors |
| 176 | *E* | Extended attributes |
| 176 + *E* | | Allocation descriptors |

### 5.2 Folder

The data of a folder is a list of file identifiers. The first one is the parent folder.

| Pos | Len | Contents |
| --- | --- | --- |
| 0 | 16 | Tag, identifier 257 |
| 16 | 2 | Version: 1 |
| 18 | 1 | Bit 0 = hidden, bit 1 = folder, bit 2 = deleted, bit 3 = parent |
| 19 | 1 | The length *L* of the name |
| 20 | 16 | Long allocation descriptor of the file entry |
| 36 | 2 | The length *U* of the program data |
| 38 | *U* | Program data |
| 38 + *U* | *L* | Name |

Zeros fill the structure to a multiple of 4 bytes. A structure can continue in the next sector.

## 6 ISO 9660

The ISO 9660 part uses names of 8 characters, a dot and 3 characters. The structures are in [cd-yellow.md](cd-yellow.md) and in the `dc_fs` documentation: [fs.md](../modules/fs.md).

## 7 Rules for a DVD-Video disc

A DVD player has a small UDF reader and does not read ISO 9660. The UDF specification thus has special rules for the files that a player needs:

1. Use UDF 1.02 with one volume and one partition.
2. Write the anchor in sector 256 and in the last sector.
3. Use ICB strategy 4 for each file entry.
4. Write each file as one continuous area.
5. Keep each file to 2³⁰ − 2048 bytes or less.
6. Use names with one byte for each character.
7. Put the `VIDEO_TS` folder in the root folder. Do not use links.

The player reads `VIDEO_TS.IFO` first. Rules 3 to 7 apply only to the files that the player needs.

These rules are for the disc maker:

- Write the ISO 9660 file system too, for older computers.
- Keep the files of a title set together, in the order of [dvd-video.md](dvd-video.md), section 2.

A DVD-ROM for computers can have other files and folders on the same disc.

## 8 Sources

- [ECMA-167](https://ecma-international.org/publications-and-standards/standards/ecma-167/), 3rd edition: the volume and file structure that UDF uses.
- [ECMA-119](https://ecma-international.org/publications-and-standards/standards/ecma-119/): the same as ISO 9660.
- [ECMA TR/112](https://ecma-international.org/publications-and-standards/technical-reports/ecma-tr-112/): the UDF specification of OSTA, as free documents. [Part 7](https://ecma-international.org/wp-content/uploads/ECMA_TR-112-7_1st_edition_december_2023.pdf) is UDF 1.02. Its section 6.9 has the rules for DVD-Video. [Part 5](https://ecma-international.org/wp-content/uploads/ECMA_TR-112-5_1st_edition_december_2023.pdf) is UDF 2.00.
- The `dc_fs` library of DeckCast.

# MBR viewer

`deckcast/fs/mbr_view.hpp` shows all fields of the first sector of a disk and finds the name of its boot code from a table of known checksums. The overview of the module is in [fs.md](fs.md).

## Use

1. Call `read_mbr_view(disk)` to read the first 512 bytes, or `view_mbr(bytes)` for bytes that you have.
2. Show the `MbrView`, or write it with `mbr_view_text()` (for a person) or `mbr_view_json()` (for a program).

The view has:

- The boot signature (55h AAh at bytes 510 and 511).
- The disk signature (bytes 440 to 443) and bytes 444 and 445 (5A5Ah marks a copy-protected disk).
- All four entries, also the empty ones: the status, the type, both CHS addresses (cylinder, head and sector), the first LBA, the number of sectors, and if the CHS addresses agree with the LBA values.
- The name of the boot code, its family and how well it agrees with the table.
- The SHA-256 and the SHA-1 of the 440 bytes of boot code, and the SHA-256 of the sector.
- The text in the boot code (each run of four or more printable ASCII bytes) and a hexadecimal dump.

The forensic report (`partition_report.hpp`) also gives the name of the boot code in `MbrFacts::boot_code_name`.

## Known boot code

`known_boot_codes()` gives the table. `identify_boot_code()` uses it:

1. 440 bytes of zeros give the family `none`.
2. The boot code that DeckCast writes (`bios_mbr_code()` and `no_bios_boot_code()`) gives the family `deckcast`.
3. Each row compares the SHA-256 of its first `bytes` bytes, after it sets the bytes of its masks to zero. The first row that agrees is the result.
4. If no row agrees, the text in the code gives the family (GRUB, Syslinux, Microsoft-style messages or LILO), with the match `text`.

| Match | Meaning |
| --- | --- |
| `exact` | All compared bytes agree. |
| `code_only` | A Windows row: the code agrees, but the messages after it do not. Windows of another language does this. |
| `text` | The table does not know the code. The text in it gives the family. |
| `none` | The code is all zeros, or nothing tells what it is. |

| Family | Rows |
| --- | --- |
| Windows | Windows 7, 8, 10 and 11 (one MBR for all), Vista, 2000, XP and Server 2003, Windows 95 OSR2, 98 and ME. |
| MS-DOS | MS-DOS 3.3 to 6.22 and the first Windows 95, and the F2 variant of FDISK /MBR. |
| GRUB | GRUB 2 `boot.img`, GRUB 2 `boot_hybrid.img` (hybrid ISO images), the Rufus variant of GRUB 2, and Grub4DOS. |
| Syslinux | `mbr.bin`, `gptmbr.bin` and `altmbr.bin` with the `_c` and `_f` variants, and the ISOLINUX hybrid ISO code (`isohdpfx.bin`, `isohdppx.bin` and their variants). |
| Other | ReactOS, KolibriOS and the two Rufus MBRs. |

Some tools write values into the boot code. The table does not compare these bytes:

| Code | Bytes that are not compared |
| --- | --- |
| Windows 2000 to 11 | The messages and their offsets after the code: the rows compare the first 300, 354 or 355 bytes. The full 440 bytes of the English version give an `exact` match. |
| Windows 95 OSR2, 98 and ME | Bytes DAh to DFh (a value that changes with the disk). |
| GRUB 2 | The BIOS parameter block (bytes 03h to 59h), the sector of the next stage, the boot drive and the drive check (bytes 5Ch to 67h). |
| Hybrid ISO code | Bytes 432 to 439 (the place of the boot image). |
| Syslinux `altmbr.bin` | Byte 439 (the partition to start). |

## Add a row

The table has only names and SHA-256 values: the repository does not keep the boot code of other systems. `tools/mbr_boot_code_hashes.py` makes the rows from the ms-sys headers and the Debian or Ubuntu packages `syslinux-common`, `isolinux` and `grub-pc-bin`. Its first lines tell how to get them. Paste its output into `kKnown` in `src/mbr_view.cpp`.

## Tests

`tests/mbr_view_test.cpp` checks the table, the DeckCast code, the guess from text, the fields, the dump and the JSON. `MbrView.IdentifiesSamples` checks real boot code: set `DC_MBR_SAMPLES` to a file with one line for each sample (the path, a tab, the expected name, a tab and the expected match). Without the variable, the test is skipped.

`BM_IdentifyBootCode` in `bench/fs_bench.cpp` measures the worst case: code that no row knows.

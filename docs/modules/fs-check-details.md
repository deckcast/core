# dc_fs: consistency checks, the finding codes

This file gives each finding code of `check_volume()`. The overview is in [fs-check.md](fs-check.md).

Each finding has a level:

- **problem**: the structure is damaged. Windows or fsck changes the volume when it repairs it, or data can be lost.
- **warning**: the structure is not as Windows writes it, but data is safe. Some warnings are normal on a volume that was not unmounted correctly.
- **info**: a fact for an examiner. It is not damage.

`clean()` is true when the report has no problem.

## All file systems

These codes come from `VolumeChecker::check_allocation()`. Each checker uses them for its cluster or block bitmap.

| Code | Level | Meaning |
|---|---|---|
| `cross-link` | problem | Two files (or two parts of one file) use the same clusters. |
| `reserved-in-use` | problem | A file uses clusters that are reserved, for example the boot area or a cluster past the end of the volume. |
| `bitmap-free-in-use` | problem | A file uses clusters that the bitmap gives as free. A new file can overwrite them. |
| `bitmap-lost` | warning | The bitmap gives clusters as used, but no file uses them. The space is lost until a repair. |

## NTFS

The passes run in this order. A pass that finds the volume too damaged to continue stops the check with the findings until that point.

### Boot sector

| Code | Level | Meaning |
|---|---|---|
| `boot-size` | problem | The boot sector gives more bytes than the source has. The end of the volume is missing. |
| `boot-mft-place` | problem | The boot sector gives a cluster for `$MFT` where record 0 is not. The checker finds `$MFT` through `$MFTMirr` or through the backup boot sector. |
| `boot-mirror-place` | problem | The boot sector puts `$MFTMirr` outside the volume or in the place of `$MFT`. |
| `boot-sector-size` | info | The sector size is not 512 bytes. |
| `boot-backup-missing` | info | The source ends before the backup boot sector, which is after the last sector of the volume. |
| `boot-backup-differs` | warning | The backup boot sector is not the same as the boot sector. |

The repair of each code is in [fs-repair-ntfs.md](fs-repair-ntfs.md). The repair also uses the codes `record-header` and `record-damaged` for its changes of a damaged record.

### MFT records

| Code | Level | Meaning |
|---|---|---|
| `mft-size-allocation` | problem | The data size of `$MFT` is larger than its allocated size. |
| `mft-record-damaged` | problem | One of the records 0 to 3 is damaged, but its copy in `$MFTMirr` is valid. |
| `record-baad` | problem | The record has the signature "BAAD": Windows found a bad update sequence and marked the record. |
| `record-signature` | problem | A record in use does not start with "FILE". |
| `record-usa` | problem | The update sequence array is outside the record or has the wrong size. |
| `record-torn` | problem | The last two bytes of a sector are not the update sequence number. The record was not written in full. |
| `record-number` | problem | The record number in the header is not the number of the record. |
| `record-allocated-size` | problem | The allocated size in the header is not the record size. |
| `record-attribute-offset` | problem | The first attribute is not after the update sequence array, or is outside the record. |
| `record-used-size` | problem | The used size is larger than the record, or does not agree with the end marker. |
| `record-sequence-zero` | warning | A record in use has the sequence number 0. |

### Attributes

| Code | Level | Meaning |
|---|---|---|
| `attribute-length` | problem | The length of an attribute is 0, is not a multiple of 8, or goes past the used size. |
| `attribute-end` | problem | The record has no end marker (0xFFFFFFFF). |
| `attribute-order` | warning | The attributes are not in the order of their type and name. |
| `attribute-type` | problem | NTFS does not have the type of the attribute, or an attribute that must be in the record is in clusters, or the opposite. |
| `attribute-duplicate` | problem | A record has two attributes with the same type, name and first cluster. |
| `attribute-name` | problem | The name of the attribute is outside the attribute or in its contents, or an attribute of this type must have no name (or, for an index, must have one). |
| `attribute-value` | problem | The value of a resident attribute is outside the attribute. |
| `attribute-alignment` | warning | The value of a resident attribute does not start on 8 bytes. |
| `compression-unit` | problem | A compressed attribute has a compression unit that is not 16 clusters, or an attribute without compression has a compression unit. |
| `runs-invalid` | problem | The run list cannot be decoded, or a run is outside the volume. |
| `runs-vcn` | problem | The runs do not cover the VCN range in the attribute header. |
| `attribute-sizes` | problem | The data size is larger than the allocated size. |
| `attribute-initialized` | problem | The initialized size is larger than the data size, or it is smaller in `$MFT`, a bitmap or another system file. |
| `data-empty-runs` | warning | A non-resident attribute with data has no runs. |
| `standard-information` | problem | `$STANDARD_INFORMATION` is shorter than 48 bytes. |
| `file-name-invalid` | problem | A `$FILE_NAME` value is too short, or its name is outside the value. |
| `file-name-namespace` | problem | The name space of a name is not POSIX, Win32, DOS or Win32 and DOS. |
| `file-name-character` | problem | A name has a zero or a "/", which no path can give. |
| `attribute-list-invalid` | problem | An entry of `$ATTRIBUTE_LIST` has a bad length or is outside the value. |
| `object-id-invalid` | problem | `$OBJECT_ID` is not 16 or 64 bytes. |
| `reparse-invalid` | problem | The reparse data is too short, or its data length does not agree with the attribute. |
| `ea-chain` | problem | The chain of extended attributes in `$EA` is bad, or does not agree with `$EA_INFORMATION`. |

### Parts of an attribute and extension records

| Code | Level | Meaning |
|---|---|---|
| `runs-gap` | problem | The parts of an attribute in different records leave a gap or overlap. |
| `attribute-allocated` | problem | The runs of an attribute do not give its allocated size. |
| `compressed-size` | problem | The compressed size of a compressed or sparse attribute is larger than its allocated size. |
| `extension-orphan` | problem | An extension record names a base record that is not in use, or that does not list the extension. |
| `attribute-list-entry` | problem | The entries of `$ATTRIBUTE_LIST` are not the attributes of the records of the file. |
| `attribute-list-record` | problem | `$ATTRIBUTE_LIST` names a record that is not an extension of this file. |

### MFT bitmap

| Code | Level | Meaning |
|---|---|---|
| `mft-bitmap-missing` | problem | `$MFT` has no `$BITMAP` attribute. |
| `mft-bitmap-read` | problem | The `$MFT` bitmap cannot be read. |
| `mft-bitmap-size` | problem | The `$MFT` bitmap has less bits than `$MFT` has records. |
| `mft-bitmap-free-in-use` | problem | A record has the in-use flag, but the bitmap gives it as free. |
| `mft-bitmap-lost` | warning | The bitmap gives a record as used, but the record is not in use. |
| `mft-size-hides-records` | problem | The bitmap gives records past the data size of `$MFT` as used. |

### System files

| Code | Level | Meaning |
|---|---|---|
| `mirror-missing` | problem | `$MFTMirr` has no data. |
| `mirror-size` | problem | `$MFTMirr` has less than 4 records. |
| `mirror-read` | problem | `$MFTMirr` cannot be read. |
| `mirror-record` | problem | A record in `$MFTMirr` is damaged. |
| `mirror-differs` | problem | A record in `$MFTMirr` is not the same as the record in `$MFT`. |
| `system-record` | problem | A system file (records 0 to 11) is not in use, or its record is damaged. |
| `attrdef-invalid` | problem | `$AttrDef` has no definitions, or its definitions are not in the order of their types. |
| `boot-file` | problem | `$Boot` has no `$DATA` for the boot area. |
| `badclus-missing` | problem | `$BadClus` has no `$Bad` stream. |
| `system-name` | problem | A system file does not have the name that NTFS gives it. |
| `volume-information` | problem | `$Volume` has no `$VOLUME_INFORMATION`, or the value is shorter than 12 bytes. |
| `volume-dirty` | warning | The dirty flag is set. Windows runs chkdsk at the next mount. |
| `log-not-clean` | warning | `$LogFile` has transactions that were not completed. |
| `log-missing` | problem | `$LogFile` has no data in clusters. |
| `upcase-read` | problem | `$UpCase` cannot be read. |
| `upcase-size` | problem | `$UpCase` does not have 131,072 bytes. |
| `upcase-invalid` | problem | The table of `$UpCase` is damaged: the upper case of an upper case letter is another letter. |
| `upcase-differs` | info | `$UpCase` is not the table of a known Windows version. The checker uses the table on the volume. |
| `windows-hibernated` | warning | `hiberfil.sys` has the "hibr" or "wake" signature. Windows can overwrite changes at the next start. |

### Flags of the records

| Code | Level | Meaning |
|---|---|---|
| `standard-information-missing` | problem | A base record has no `$STANDARD_INFORMATION`. |
| `folder-flag` | warning | A record has `$I30` but no folder flag, or the folder flag but no `$I30`. |
| `file-name-directory-flag` | warning | The folder flag in `$FILE_NAME` does not agree with the record. |
| `folder-has-data` | warning | A folder has an unnamed `$DATA` attribute. |
| `data-missing` | problem | A file has no unnamed `$DATA` attribute. |
| `data-flags` | problem | `$DATA` is compressed and encrypted, or it is encrypted but the file has no `$EFS` stream with the keys. |
| `si-flags` | warning | The sparse, compressed or encrypted flags in `$STANDARD_INFORMATION` do not agree with `$DATA`, or the encrypted flag is set without an `$EFS` stream. |
| `reparse-flag` | problem | The reparse flag and the `$REPARSE_POINT` attribute do not agree. |

### Indexes

One walker reads all B+ trees: the `$I30` folder indexes, `$SII` and `$SDH` of `$Secure`, `$R` of `$Reparse`, `$O` of `$ObjId`, and `$O` and `$Q` of `$Quota`.

| Code | Level | Meaning |
|---|---|---|
| `index-root` | problem | `$INDEX_ROOT` is missing or too short, or its header is bad. |
| `index-block-size` | warning | The index block size is not the size in the boot sector, or the clusters for each block do not agree with it. |
| `index-allocation-resident` | problem | `$INDEX_ALLOCATION` is resident. |
| `index-bitmap-missing` | problem | An index with `$INDEX_ALLOCATION` has no `$BITMAP`. |
| `index-bitmap-size` | problem | The index bitmap has less bits than the index has blocks. |
| `index-node` | problem | The header of a node is bad, or an entry is outside the node. |
| `index-node-size` | problem | The allocated size in the header of a node is not the space of the node. |
| `index-end-entry` | warning | A node has no end entry. |
| `index-subnode` | problem | An entry points to a block outside `$INDEX_ALLOCATION`. |
| `index-loop` | problem | Two entries point to the same block. |
| `index-block-read` | problem | An index block cannot be read. |
| `index-block-signature` | problem | An index block does not start with "INDX". |
| `index-block-torn` | problem | An index block was not written in full. |
| `index-block-vcn` | problem | The VCN in the block is not the VCN of the block. |
| `index-order` | problem | Two keys are not in the order of the collation rule. Windows cannot find the second key. |
| `index-duplicate-name` | problem | A folder has two entries with the same name. |
| `index-node-flag` | warning | The flag of a node does not agree with its entries. |
| `index-depth` | problem | The leaves are not all at the same depth. |
| `index-bitmap-free-in-use` | problem | The tree uses a block that the index bitmap gives as free. |
| `index-bitmap-lost` | warning | The index bitmap gives a block as used, but the tree does not use it or the index does not have it. |
| `index-key` | problem | The key of a folder entry is not a valid `$FILE_NAME`. |
| `index-key-parent` | problem | The parent in the key is not the folder of the index. |
| `index-sequence-zero` | warning | A folder entry has the sequence number 0. |
| `index-entry-dangling` | problem | A folder entry names a record that is not in use. |
| `index-entry-stale` | problem | A folder entry names a record whose sequence number or name is not the same. |
| `index-directory-flag` | warning | The folder flag in the key does not agree with the record. |
| `index-size-stale` | info | The size in a folder entry is not the size of the file. Windows updates this size only sometimes. |

### Names and links

| Code | Level | Meaning |
|---|---|---|
| `record-no-name` | warning | A base record in use has no `$FILE_NAME`. |
| `parent-sequence` | warning | The sequence number of the parent in `$FILE_NAME` is not the sequence number of the parent. |
| `orphan-name` | problem | A `$FILE_NAME` has no entry in the index of its parent folder. |
| `orphan-parent` | problem | The parent of a `$FILE_NAME` is not a folder in use. |
| `file-name-dos-only` | problem | A file has a short name (DOS) without its long name. |
| `link-count` | warning | The link count in the record is not the number of `$FILE_NAME` attributes. |
| `unreachable` | problem | No path of folders from the root reaches the record. |
| `time-si-before-fn` | info | Forensic: the creation date in `$STANDARD_INFORMATION` is earlier than the date in `$FILE_NAME`. A tool can have changed the date. |
| `time-si-whole-seconds` | info | Forensic: the dates in `$STANDARD_INFORMATION` have no fraction of a second. A tool can have set them. |

### $Secure and $Extend

| Code | Level | Meaning |
|---|---|---|
| `secure-sds-missing` | problem | `$Secure` has no `$SDS` stream. |
| `secure-sds-read` | problem | `$SDS` cannot be read. |
| `secure-sds-entry` | problem | The header of a security descriptor is bad. |
| `secure-sds-hash` | problem | The hash of a security descriptor is not the hash of its data. |
| `secure-sds-mirror` | problem | The copy of a descriptor 256 KiB later is not the same. |
| `secure-sii` | problem | An entry of `$SII` does not agree with `$SDS`. |
| `secure-sdh` | problem | An entry of `$SDH` does not agree with `$SDS`. |
| `security-id-dangling` | problem | A file has a security ID that `$SII` does not have. |
| `reparse-entry-stale` | problem | An entry of `$Reparse` names a file without that reparse point. |
| `reparse-entry-missing` | problem | A file with a reparse point has no entry in `$Reparse`. |
| `object-id-stale` | problem | An entry of `$ObjId` names a file without that object ID. |
| `object-id-missing` | warning | A file with an object ID has no entry in `$ObjId`. |
| `usn-journal` | problem | `$UsnJrnl` has no `$J` stream. |
| `usn-past-journal` | warning | The USN of a file is past the end of `$J`. |
| `deleted-pending` | info | `$Deleted` has files that are deleted but still open. |

### Clusters

| Code | Level | Meaning |
|---|---|---|
| `bitmap-size` | problem | `$Bitmap` has less bits than the volume has clusters. |
| `bitmap-tail` | warning | `$Bitmap` gives clusters after the end of the volume as free. A program can put a file there. |
| `bitmap-read` | problem | `$Bitmap` cannot be read. |
| `compressed-unit` | problem | Only with `deep`: a compression unit of a compressed file cannot be expanded. |

Then the codes of [All file systems](#all-file-systems) for the clusters of all files.

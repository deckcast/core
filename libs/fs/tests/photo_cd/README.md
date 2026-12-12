# Photo CD test vectors

These files are the clean-room test vectors of the Photo CD reader. A separate writer made them from the format description only. They contain no Kodak sample images.

| File | Contents |
| --- | --- |
| `IMG_A_BASE.PCD.gz` | An Image Pac with Base, Base/4 and Base/16 only. Rotation code 1. |
| `IMG_B_16BASE.PCD.gz` | An Image Pac with 4Base and 16Base. Rotation code 0. |
| `INFO.PCD`, `OVERVIEW.PCD` | The disc files for a disc with A as IMG0001 and B as IMG0002. |
| `DISC.BIN.gz`, `DISC.CUE` | The full disc image: 2210 raw Mode 2 sectors. |
| `expected.json` | The SHA-256 of each file, and of each decoded plane and RGB picture. |

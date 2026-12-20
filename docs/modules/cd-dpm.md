# Sector angles (DPM)

This file gives the details of `deckcast/cd/dpm.hpp` and `deckcast/formats/dpm.hpp`. The overview is in [cd.md](cd.md#sector-angles-dpm).

## Data

`DpmData` is in dc_formats (`deckcast/formats/dpm.hpp`), thus dc_fs can keep it with an image without dc_cd. dc_cd gives the same names in `dc::cd`. `DpmData` has the layout of the DPM block of an Alcohol 120% MDS file:

| Field | Meaning |
| --- | --- |
| `start` | The sector at angle 0. |
| `resolution` | The sectors from one entry to the next. |
| `entries` | Entry i is the angle of sector `start + (i + 1) × resolution` from the start sector, in 1/256 turns, with the whole turns. The entries only grow. |

- `turns(lba)` interpolates linearly between two entries. The first interval starts at angle 0. The sectors after the last entry, up to `end()`, use the last interval.
- `density(lba)` gives the turns for each sector in the interval of the sector.
- `lba_at(turns)` is the inverse of `turns()`.

A DPM file (`write_dpm_file()`, `read_dpm_file()`) is plain text: the line `DeckCast DPM 1`, then `start N`, `resolution N`, `entries N`, and the entries, 16 on each line. `dpm_file_for()` gives the name next to an image: the image name with the extension `.dpm`.

## Measure

A drive that turns the disc at a constant angular velocity (CAV) ends a read when the sector passes the head. Thus the time between two reads is a whole number of turns plus the angle between the two sectors.

1. Points: the first sector, the sectors 1, 2, 4 ... from it (up to the resolution), and the sector of each entry. The resolution is `settings.resolution`, or the sectors divided by `settings.samples` (2000) when it is 0. The anchor is the last point.
2. Period: the anchor is read `period_reads` times. Between two reads of the anchor, 4 to 6 sectors far from it are read, so that the anchor does not come from the cache and the gaps have different whole numbers of turns. `find_rotation_period()` tries the periods from the shortest gap down to 2 ms and keeps the longest period whose score (the mean of cos(2π gap / T)) is near the best score. A least-squares fit to the whole turns of each gap then gives the period.
3. Pass: the points are read from the last to the first. The read-ahead of a drive holds the sectors after a read, so a point below all earlier reads does not come from the cache. After each 32 points the anchor is read again, after reads of 3 points far above the last point (read long ago, so not in the cache).
4. Turns of the disc: each anchor read is a whole number of turns after the last good one. That number is the gap divided by the period, rounded; the period then becomes the gap divided by that number, so a slow change of the speed of the drive is followed. An anchor read that is more than 0.2 turns from a whole number came from the cache and is left out.
5. Angle of a point: the turns of the disc at the time of its read, linear between the two anchor reads around it. Each angle is measured from the anchor, not from the point before it, so the errors do not add up over the disc.
6. Passes: `passes` (2) passes. The angle of a point is the mean of its passes on the circle. `spread` is the mean difference between the passes and the mean.
7. Unwrap: from the first point, the whole turns to each point come from the density of the two intervals before it, extended linearly. The measured angle then gives the part of a turn. A point that no pass read gets the predicted angle.

A read that fails with `io` (a bad sector) is left out; the next read goes on. Other errors stop the measure. `cancel` stops it with `conflict`.

## Precision and time

- Timing noise: a drive on SATA has a noise of about 10 to 50 µs for each command; on USB about 125 µs or more. At 2000 rpm (30 ms for each turn), 50 µs is 0.6°. Each entry has the noise of one read (less with more passes). The error does not grow along the disc.
- The density from the points before each point must be correct to less than half a turn over one interval. With 2000 entries on a CD (166 sectors, 8 to 18 turns for each interval), the tests pass with a noise of 0.5 ms (6° of each turn) and a speed that moves by 0.1 %.
- An entry has steps of 1/256 turn (1.4°).
- Time: each read waits for the command and for its sector, about 2 turns. A CD with 2000 entries and 2 passes needs about 4 500 reads: about 4 to 5 minutes at 2000 rpm.
- A drive that does not accept CAV turns the disc at a constant linear velocity, so the period changes along the disc. The anchor reads follow a slow change, but the angles near a change of speed are not good.

## Tests

`libs/cd/tests/dpm_test.cpp` uses `SpinningDisc`: a CAV disc with the spiral of a CD (with a pitch of 1.52 µm or 1.6 µm), a random command time of 0.3 to 2.7 turns, timing noise, a speed that changes by a sine over each minute, a read-ahead cache of 4 segments of 64 sectors, and bad sectors. The tests check the interpolation, the DPM file, the period, a measure with a bad sector, and a whole CD with noise, a change of speed and the cache.

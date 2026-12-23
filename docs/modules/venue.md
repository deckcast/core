# dc_venue

`dc_venue` is layer 3 of core. It holds the plan of a night in a venue, which Floor and Vox share: the blocks of the night, the moments at a fixed time, and the handover from one program to the other. It uses `dc_base` and `dc_db`. It has no window: the screens are for `dc_venue_ui`.

These functions are not for the audio thread, because they allocate and use the database.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/venue/night.hpp` | `Night`, `NightBlock`, `NightMoment`, `Handover`, `NightPlan` and the rules |
| `deckcast/venue/night_store.hpp` | `NightStore`: the plans in the shared database |

## Times

All times are in milliseconds since 1970-01-01 00:00 UTC. Thus a night can go past midnight or past a daylight saving change, and each block keeps its length. The program changes a time to local time when it shows it. The functions get the current time as a parameter and do not read a clock.

Nights that repeat each week are not in this version. They need the time zone rules of `dc_base`.

## Which block has the room

`NightPlan::current_block(now)` gives the block that has the room. Floor and Vox call the same function, so they always agree.

- A block of a different program gets the room only when its handover is done. Thus a late singer keeps the room past the planned end.
- A block of the same program starts at its time. A block with no program also starts at its time.
- A gap in the plan keeps the block before it.
- Before the first block and after the end of the last block, there is no block.

The program of this block also controls the lights.

`late_ms(now)` tells how late the night is. `problems()` finds overlaps, gaps, empty blocks, and parts that are outside the night. A plan with problems still works.

## Handover

A night can have one open handover.

| State | `release` | `start` | `take_over` | `cancel` |
| --- | --- | --- | --- | --- |
| `requested` | `released` | conflict | `done` | `cancelled` |
| `released` | conflict | `done` | `done` | `cancelled` |
| `done`, `cancelled` | conflict | conflict | conflict | conflict |

1. One program calls `request_handover()`.
2. The program that stops ends its song, fades, and sends `release`.
3. The next program starts to play and sends `start`.

A person can use `take_over` at any time before the end, for example when the other program does not answer. This is the one button for the change of program.

When the handover is done, the first block ends at that time and the next block starts at that time. Thus the plan shows the real times.

Two programs can send an event at the same time. The store changes the row only when it is still in the old state. The second program gets `ErrorCode::conflict`: read the plan again.

## Moments

`due_moments(now, app)` gives the moments that a program must do now. Before the program does one, it calls `claim_moment()`. Only one program gets `true`, so each moment happens one time.

For `house_lights`, send the level one time. Do not send it again, because a switch of the venue can override it.

## Changes from other programs

`NightStore` uses `db::ChangeTracked`. Each change records the entity `night` with the ID of the night in the change log of the database. A program polls `db::ChangeReader`, and calls `plan()` again for each changed night. Refer to [db.md](db.md).

```cpp
auto store = dc::venue::NightStore::open(std::move(connection), "vox");
auto plan = store.value()->plan(night);
if (const auto* block = plan.value().current_block(now)) {
    show(block->title);
}
```

`move_rest(night, now, by)` moves the rest of the night. It moves the end of the block that has the room, all the later blocks, and the waiting moments after `now`.

## Tables

| Table | Contents |
| --- | --- |
| `venue_night` | The nights |
| `venue_block` | The blocks of a night |
| `venue_moment` | The moments of a night and their states |
| `venue_handover` | The handovers of a night and their states |

The schema has one text for all back ends. Only the type of the key, the type of the texts and the start and end of `CREATE TABLE` are different. A night removes its rows with foreign keys. The store removes the handovers of a block, because SQL Server refuses a second cascade path.

## Benchmarks

`dc_venue_bench` measures a read of a plan, the search for the current block, `move_rest()` and a handover, for nights of 10 and 100 blocks. A usual night has 5 to 20 blocks.

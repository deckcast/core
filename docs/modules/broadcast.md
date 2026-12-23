# dc_broadcast

`dc_broadcast` is layer 3 of core. It holds the rules and the data of a station, which Air, Roll and Backline share. This version has the schedule: the channels, the shows, their repeat times and the changes of single events. It uses `dc_base` and `dc_db`. It has no window and no server: the screens are for `dc_broadcast_ui`.

These functions are not for the audio thread, because they allocate and use the database.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/broadcast/schedule.hpp` | `Channel`, `Show`, `ShowTime`, `ShowChange`, `ChannelPlan`, `ShowInstance`, `on_air()` and `find_problems()` |
| `deckcast/broadcast/plan_store.hpp` | `PlanStore`: the interface to the plans |
| `deckcast/broadcast/local_plan_store.hpp` | `LocalPlanStore`: the plans in a database |

## The plan and the events

A `Show` has a title and presenters, but no time. A `ShowTime` gives it a start, a length and a repeat rule. One show can have many show times. A `ShowChange` cancels or changes one event of a show time.

`ChannelPlan::instances(from, to)` gives the real events in a time span. It does not save them, so a change of a rule shows at once.

```cpp
auto store = dc::broadcast::LocalPlanStore::open(std::move(connection), "air");
auto week = store.value()->instances(channel, monday_ms, next_monday_ms);
if (const auto* show = dc::broadcast::on_air(week.value(), now_ms)) {
    show_title(show->title);
}
```

The repeat rules are the RRULE of iCalendar. Refer to [base.md](base.md).

## Times and clock changes

The plan keeps local times in the zone of the channel. The events have UTC times in milliseconds.

- A show at 07:00 starts at 07:00 on each day, also after the clocks change.
- The length is the length on the clock. A show from 00:00 to 06:00 always ends at 06:00. It is 5 hours long on the day when the clocks go forward, and 7 hours long on the day when they go back.
- A start or an end in the missing hour moves to the time of the change. Thus two shows that meet on a usual day also meet on that day.
- A show that is fully in the missing hour does not occur on that day.
- A start in the hour that occurs two times uses the first one.

## Two shows at the same time

`on_air()` selects the show with the highest priority, then the later start, then the higher key. All programs use this function, so they always agree.

`find_problems()` gives the gaps, and the overlaps of shows with the same priority. A special show with a higher priority can cover a usual show without a problem.

## Changes of single events

A change names its event by the start before the change. When a person later edits the show time, the series can lose this event. `instances()` then ignores the change, and `lost_changes()` gives it, so that a person can remove it.

One event can have one change. A second one gives `ErrorCode::conflict`.

## Stores

`PlanStore` has the same functions for a program that works alone and for a program that works with a server. The base class checks the values. A derived class only reads and writes the rows. `LocalPlanStore` uses a database. A store for the Backline API is planned.

`save()` adds a row when its key is 0, and changes the row when it has a key. A row does not move to a different parent. `remove()` removes a row and all the rows below it.

`LocalPlanStore` uses `db::ChangeTracked`. Each write records the entity `channel` with the key of the channel. A program polls `db::ChangeReader`, and reads the plan again for each changed channel. Refer to [db.md](db.md).

## Tables

| Table | Contents | Parent |
| --- | --- | --- |
| `broadcast_channel` | The channels | None |
| `broadcast_show` | The shows | Channel |
| `broadcast_show_time` | The times and the repeat rules | Show |
| `broadcast_show_change` | The changes of single events | Show time |

## Benchmarks

`dc_broadcast_bench` measures a station with 24 or 168 show times, and with up to 10 changes for each one. On one x86-64 cloud CPU, a Release build gives these times for 168 show times:

| Operation | Time |
| --- | --- |
| Read a plan with 1,680 changes | 0.74 ms |
| Find the events of a week, no changes | 0.09 ms |
| Find the events of a week, 1,680 changes | 0.17 ms |
| Find the problems and the show on air in a week | 0.4 µs |
| Save a show time | 11 µs |

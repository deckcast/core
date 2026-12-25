# dc_broadcast_ui

`dc_broadcast_ui` is layer 5 of core and the screen library of the `broadcast` kit. It holds the screens that Air and Roll share. It uses `dc_broadcast` for the rules and the data, and `dc_app` and `dc_ui` for the window.

Both programs use the same code. A radio channel shows milliseconds as seconds, and a TV channel shows frames.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/broadcast_ui/station_link.hpp` | `Station`, `StationView` and `StationLink`: the data of the pages, read and written on a worker thread |
| `deckcast/broadcast_ui/station_page.hpp` | `StationPage` and `DayPage`: the base classes of the pages |
| `deckcast/broadcast_ui/schedule_page.hpp` | `SchedulePage`: the shows in a day, a week or a month |
| `deckcast/broadcast_ui/rundown_page.hpp` | `RundownPage`: the items of one day |
| `deckcast/broadcast_ui/day_log_page.hpp` | `DayLogPage`: what played on one day |
| `deckcast/broadcast_ui/clockwheel_page.hpp` | `ClockwheelPage`: the clockwheels, the weights and the rotation rules |
| `deckcast/broadcast_ui/hour_strip.hpp` | `HourStrip`: the slots of an hour on one line |
| `deckcast/broadcast_ui/drift_chart.hpp` | `DriftChart`: the largest difference from the plan in each hour |
| `deckcast/broadcast_ui/state_table.hpp` | `StateTable`: a table with a color for each cell, which keeps its selection |
| `deckcast/broadcast_ui/station_fields.hpp` | The groups of fields that the dialogs share, and `ItemPicker` |
| `deckcast/broadcast_ui/channel_clock.hpp` | `ChannelClock`: the times of a channel as text, in its time zone and with its frames |
| `deckcast/broadcast_ui/station_text.hpp` | The names and sentences of the screens |

## Add the pages to a program

```cpp
auto station = dc::broadcast_ui::Station::open(database, "air");
link_ = std::make_unique<dc::broadcast_ui::StationLink>(
    std::move(station).value(), post, now_ms, [this] { return library(); });
rundown_ = std::make_unique<dc::broadcast_ui::RundownPage>(
    root, pages.add_page(), post, *link_, dc::broadcast_ui::PageOptions{.kind = dc::broadcast::ChannelKind::radio});
```

1. Make one link for all the pages. Thus all pages show the same channel and the same day.
2. Give functions for the present time and for the library. The worker thread calls them, so they must be safe on any thread.
3. Call `tick()` of the page on the screen each second.
4. Destroy the link before the pages.

The library is a shared pointer to a list that does not change. When the music library changes, make a new list.

## What the pages show

| Page | The person can |
| --- | --- |
| Schedule | Add shows and times, change or cancel only one event, put back the usual show, and see the shows with the same time |
| Rundown | Make the rundown of a day, insert items from the library or live items, and change, move and remove items |
| Day log | Compare the plan with what played, and show only the differences |
| Clockwheel | Make clockwheels, change their slots, and set the weights of the categories and the rotation rules |

Each page has the list of the channels at the top. When there is no channel, the page asks the person to make the first one.

## Rules of the rundown page

- An item that started does not change.
- A new rundown of the present day starts at the next full hour when the present hour has a plan.
- After a change, the soft items move, the hard items stay, and the page shows each song that has no time.
- When a different program changed the item at the same time, the page saves nothing and shows a notice.
- `set_on_air()` tells the page which item plays. Without a call, the page uses the planned times.

## Threads

`StationLink` is a `StoreLink`. Refer to [db.md](db.md). It reads the view again when a program changed the channel, its rundown or its log, and after one minute, because the present day changes at midnight.

## Tests

The tests use one database with two connections: one for the page and one for a different program. The golden images are in `libs/broadcast_ui/tests/golden`. They show each page with the colors of Air and of Roll. To make new ones, run the tests with `DC_UI_UPDATE_GOLDEN=1` and check the pictures.

## Benchmarks

`dc_broadcast_ui_bench` uses a day with 652 items. On one x86-64 cloud CPU, a Release build gives these times:

| Operation | Time |
| --- | --- |
| One tick with no change | 0.15 ms |
| Read the day again and fill the rundown page | 2.8 ms, of which 0.8 ms on the UI thread |
| Draw the full rundown page at 1280 x 760 with the CPU renderer | 7.7 ms |
| Search 100,000 items for a text that does not occur | 5.8 ms |

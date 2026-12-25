# dc_venue_ui

`dc_venue_ui` is layer 5 of core and the screen library of the `venue` kit. It holds the screens that Floor and Vox share. It uses `dc_venue` for the rules and the data, and `dc_app` and `dc_ui` for the window.

This version has the page of the night. The guest page, the crowd screens and the quiz come with their rules.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/venue_ui/night_page.hpp` | `NightPage`: the page of the night. `HandoverStatus`, `handover_status` and `handover_edit` |
| `deckcast/venue_ui/night_timeline.hpp` | `NightTimeline`: the blocks of a night on one line |
| `deckcast/venue_ui/night_link.hpp` | `NightLink`: reads and writes the shared database on a worker thread |
| `deckcast/venue_ui/night_text.hpp` | `VenueClock`, and the names and sentences of the screens |

## Add the page to a program

```cpp
auto store = dc::venue::NightStore::open(profile, "vox");
page_ = std::make_unique<dc::venue_ui::NightPage>(
    root, pages.add_page(), post, std::move(store).value(),
    dc::venue_ui::NightPage::Options{.app = "vox", .clock = VenueClock(zone, false), .now = now_ms});
```

1. Give the page a store that no other part of the program uses, because the worker thread uses it.
2. Give the time zone of the venue. The texts, the dialogs and the repeated nights use it.
3. Call `tick()` each second.

## What the page shows

| Part | Contents |
| --- | --- |
| Night | The nights that are not over, the time line, the state of the night, and the buttons to move the rest of the night by 5 minutes and to repeat the night |
| Fixed moments | The moments of the night with their states |
| Handover | What comes next, and the one button for the change of program |

- A double click or Enter opens a block or a moment. The dialog can change and remove it.
- A person types only the time of day. A time after midnight goes to the next date.
- A planned night of a series is made when a person selects it.
- A notice shows the first problem of the plan. The plan still works.

## Handover

`handover_status()` finds the action of the main button. A hot key or a controller of the program can use the same function.

| State | Button in the program that has the room | Button in the next program |
| --- | --- | --- |
| No handover | "Hand over to Floor" | "Take the room from Vox" |
| A handover is open | "Start Floor now" | "Start Floor now" |

"Take the room" and "Start now" do not wait for the other program.

The page does not play sound. The program adds a function with `link().on_view()` and reads `open_handover()`:

1. The program that stops ends its song, fades, and sends `HandoverEvent::release` with `link().edit()`.
2. The next program sees the state `released`, starts to play, and sends `HandoverEvent::start`.

## Threads

`NightLink` does all the database work on a worker thread, one piece at a time. Thus a slow network does not stop the window. The edits run in the order of the calls. After each edit, the link reads the plan again, also when the edit failed.

`poll()` reads the change log. The page reads the plan again only when a program changed a night or a series, or after ten minutes. When the connection is lost, the page shows one notice until the connection is back.

## Tests

The tests use the page of Floor and the page of Vox on one database. The golden images are in `libs/venue_ui/tests/golden`. To make new ones, run the tests with `DC_UI_UPDATE_GOLDEN=1` and check the pictures.

## Benchmarks

`dc_venue_ui_bench` measures the sentences of one tick, one tick with a poll of the database, and the picture of the full page.

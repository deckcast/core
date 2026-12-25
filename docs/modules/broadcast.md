# dc_broadcast

`dc_broadcast` is layer 3 of core. It holds the rules and the data of a station, which Air, Roll and Backline share. It has the schedule, the clockwheels, the rundown, the rules that play a rundown, the log of what played, the alarms, the campaigns, the index of the recordings, the messages, the scripts, the triggers, the broadcast delay, the guests, the emergency alerts, the captions, the advert markers, and the reports. It uses `dc_base` and `dc_db`. It has no window and no server: the screens are in [dc_broadcast_ui](broadcast_ui.md).

These functions are not for the audio thread, because they allocate and use the database.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/broadcast/schedule.hpp` | `Channel`, `Show`, `ShowTime`, `ShowChange`, `ChannelPlan`, `ShowInstance`, `on_air()` and `find_problems()` |
| `deckcast/broadcast/clockwheel.hpp` | `Clockwheel`, `ClockSlot`, `ItemKind`, `StartMode` and `ChannelRules` |
| `deckcast/broadcast/tick_rate.hpp` | `TickRate`: the milliseconds of radio or the frames of TV |
| `deckcast/broadcast/rotation.hpp` | `Rotation`: the choice of the next song, with weights and separation rules |
| `deckcast/broadcast/rundown.hpp` | `RundownMaker`, `Rundown`, `RundownItem`, `MediaItem` and `RundownProblem` |
| `deckcast/broadcast/rundown_edit.hpp` | `insert_item()`, `replace_item()`, `remove_item()`, `move_item()`, `retime()` and `find_gaps()`: the changes of a rundown |
| `deckcast/broadcast/runner.hpp` | `RundownRunner`: the base class that plays a rundown |
| `deckcast/broadcast/as_run.hpp` | `AsRunEntry` and `AsRunState`: one entry of the log |
| `deckcast/broadcast/day_log.hpp` | `DayLog`: the rundowns and the as-run logs in a database |
| `deckcast/broadcast/day_summary.hpp` | `summarize()` and `DaySummary`: the numbers of one day, from the log and the rundown |
| `deckcast/broadcast/alarm.hpp` | `AlarmRule` and `AlarmMonitor`: the rules that find silence, a wrong loudness, a bad picture or a lost link |
| `deckcast/broadcast/alarm_log.hpp` | `AlarmLog` and `Alarm`: the alarms and their answers in a database |
| `deckcast/broadcast/campaign.hpp` | `Campaign` and `CampaignPlanner`: what a customer bought, and the choice of the adverts for the breaks |
| `deckcast/broadcast/campaign_store.hpp` | `CampaignStore`: the campaigns in a database |
| `deckcast/broadcast/spot_picker.hpp` | `SpotPicker`: the interface between the rundown and the choice of the adverts |
| `deckcast/broadcast/recording_index.hpp` | `RecordingIndex`, `Recording` and `clip_parts()`: which file has a time, and which files are old |
| `deckcast/broadcast/moderation.hpp` | `Message`, `ModerationRules` and `Moderator`: the messages of the listeners and the rules for them |
| `deckcast/broadcast/inbox.hpp` | `Inbox`: the messages in a database |
| `deckcast/broadcast/script.hpp` | `Story`, `Script`, `read_time_ms()` and `script_times()`: the texts of a newsroom and their times |
| `deckcast/broadcast/script_store.hpp` | `ScriptStore`: the stories and the scripts in a database |
| `deckcast/broadcast/command.hpp` | `Command` and `CommandKind`: the actions that a trigger can start |
| `deckcast/broadcast/trigger.hpp` | `Trigger` and `TriggerMap`: from a button, a contact or a cue tone to a command |
| `deckcast/broadcast/trigger_store.hpp` | `TriggerStore`: the triggers in a database |
| `deckcast/broadcast/station_control.hpp` | `StationControl`: the base class that does the commands |
| `deckcast/broadcast/delay.hpp` | `DelayControl`: the length and the states of the broadcast delay |
| `deckcast/broadcast/guests.hpp` | `GuestList` and `GuestRules`: the guests and the rules for the air |
| `deckcast/broadcast/emergency.hpp` | `Alert`, `AlertRules` and `next_alert()`: the states and the priority of the emergency alerts |
| `deckcast/broadcast/emergency_log.hpp` | `AlertLog`: the emergency alerts in a database |
| `deckcast/broadcast/splice.hpp` | `find_breaks()`, `encode_splice()` and `decode_splice()`: the advert breaks and their SCTE 35 markers |
| `deckcast/broadcast/caption.hpp` | `split_captions()`, `to_webvtt()` and `to_srt()`: the captions and their files |
| `deckcast/broadcast/cue_tone.hpp` | `cue_tones()` and `CueToneReader`: the tone sequences of a network |
| `deckcast/broadcast/reports.hpp` | The as-run, proof-of-play, campaign, music, alarm and emergency reports, and the report of use for SoundExchange |
| `deckcast/broadcast/segment_timer.hpp` | `SegmentTimer`, `local_ms_of_day()`, `ms_to_top_of_hour()` and `format_clock()` |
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

## From the plan to the air

```mermaid
flowchart LR
    P["ChannelPlan<br/>shows and clockwheels"] --> M["RundownMaker"]
    L["Library<br/>MediaItem"] --> M
    M --> R["Rundown"]
    R --> D[("DayLog")]
    R --> N["RundownRunner<br/>Air or Roll"]
    N -->|as-run entries| D
```

## Clockwheels

A `Clockwheel` has the parts of one hour. It repeats in each hour. A show can have its own clockwheel. `ChannelRules` has the clockwheel for all the other hours.

| Slot | Items |
| --- | --- |
| `category` | One item that the rotation picks from a category |
| `fill` | Items of a category until the length is full, for example an advert break |
| `item` | One item of the library, for example the news |
| `source` | A live source, or a graphic over the item before it |

A soft slot starts when the item before it ends. A hard slot starts at its time after the full hour.

## Rundown

`RundownMaker::make()` fills the slots and finds the start times. These are its rules:

- It always makes full local hours.
- A show starts at its time, and cuts the item before it. When it starts in the middle of an hour, the slots before that time are not used.
- A song is left out when it has no time, or when the slots after it that are not songs would then have no time.
- Songs of the weighted categories fill an open time.
- A hard start cuts the item before it.
- When a category has no item, a song of the weighted categories takes its place.

The same plan, library and plays always give the same rundown. The order of the library and the keys of the database have no effect. Thus Air and Backline make the same rundown.

`Rundown::problems` tells a person what is not correct: a slot without an item, an item without time, a song that repeats too soon, and an open time.

### Times and frames

All the times are UTC in milliseconds. A TV channel sets `ChannelRules::rate`, for example 30000/1001. Then each item starts at a frame and its length is a number of frames. `TickRate::to_tick()` gives the exact frame back from a time. Radio uses the same code with 1000 ticks in one second.

## Changes of a rundown

A change has two steps. First, `insert_item()`, `replace_item()`, `remove_item()` or `move_item()` changes the list and gives an index. Then `retime()` gives new times to the items from this index.

- A soft item starts at the end of the item before it. A hard item keeps its time and cuts the item before it.
- An item that was cut gets more of its length back when there is time.
- A song that has no time before a hard start is in `Retimed::left_out`. When an item of a different kind has no time, `retime()` gives an error, because an advert must not go away without a message.
- A graphic goes with the item below it.
- `move_item()` gives an error when an item would go before a hard start that has no free time before it.

`find_gaps()` finds the times in which nothing is planned.

## Rotation

`Rotation` first draws a category by its weight. Then it takes the item in it that played least recently and that obeys the separation rules. When no item obeys the rules, it takes the item that played least recently, so that the station does not go silent.

It keeps an index of each category in the order of the last play. Thus a pick usually looks at a few items only. The benchmark compares it with a search of all the items:

| Items | Index | Search of all the items |
| --- | --- | --- |
| 10,000 | 1.1 µs | 57 µs |
| 100,000 | 2.3 µs | 660 µs |
| 1,000,000 | 2.8 µs | 12,000 µs |

The index of 100,000 items takes about 27 ms to make. Call `set_library()` only when the library changes.

## Runner

`RundownRunner` has the rules for the time. A program derives a class and writes `prepare()`, `start()`, `stop()` and `log()`. It can also write `fill()` for Auto DJ. The program calls `advance()` often, for example 50 times in one second.

- A soft item starts at the exact end of the item before it, also when the call of `advance()` is some milliseconds late. Thus a long sequence does not drift.
- A hard item starts at its time. It cuts the item on air, and the soft items that wait before it are skipped.
- After a restart, the runner joins the item that is due now.
- An item that fails is in the log, and the next item starts at once.
- An item with the same start and end is open: it plays until `ended()`, `play_next()` or a hard start.

`forecast()` gives the real times of the waiting items. `spare_ms()` gives the time that is left before the next hard start.

Use the runner on one control thread. It must not be on the audio thread.

A person can also show a graphic over the item on air with `show_graphic()`. It does not change the rundown.

## Day log

`DayLog::save()` replaces the rundown of its hours. `DayLog::append()` adds as-run entries. The as-run log stays when a person removes the channel, because a station must keep its records. A text longer than 200 bytes is cut.

A runner logs an item at its end. After a failure of the computer, the item that was on air is not in the log.

`summarize()` counts the items on air, the items that were not planned, the items that failed, the adverts and the hard starts on time. It also gives the largest difference from the plan in each local hour. An item is on time when the difference is not more than `on_time_ms`.

## Alarms

The program measures its own output and gives each value to an `AlarmMonitor`. A program has one monitor for each rule and source. The monitor must be on a control thread. The audio thread only gives its meter values to this thread.

| Rule | Value | Start of the alarm |
| --- | --- | --- |
| `AlarmRule::silence()` | Loudness in LUFS, or level in dBFS | Below -50 for 10 s |
| `AlarmRule::loudness()` | Short-term loudness in LUFS | More than 6 LU from the target for 30 s. A value below -70 is ignored |
| `AlarmRule::black_picture()` | Mean brightness, 0 to 1 | Below 0.02 for 10 s |
| `AlarmRule::frozen_picture()` | Mean difference of two pictures, 0 to 1 | Below 0.0005 for 20 s |
| `AlarmRule::lost_link()` | 1 when the link is up, 0 when it is down | Down for 5 s |

The differences are only values, so one structure holds all the rules. An alarm ends when the values are good for the clear time. A value that is not a number is wrong. When no value comes for 10 s, this is also wrong, because the part that measures does not work. The link rule does not have this limit.

`AlarmLog::record()` writes the changes. There is only one open alarm for a channel, a kind and a source. When a program starts again during an alarm, the open alarm continues. The first good time of a monitor also gives an end, which closes an alarm from before the start.

`AlarmLog::answer()` writes the person and the time. The first person stays in the log. A second answer gives `ErrorCode::conflict`. The alarm stays open until the values are good.

The library does not send messages. Backline sees the entity `alarm` in the change log and tells people about it.

## Campaigns

A `Campaign` has its adverts, its days and hours, and a target. It can have a limit for each day, a shortest time between two plays, and a priority. `check()` gives a message for a value that is not correct.

`CampaignPlanner` selects the adverts of the breaks:

1. It divides the plays that are left by the days that are left. Thus the next days get the plays that a day lost.
2. In a day, it spreads the plays evenly over the hours of the campaign.
3. The campaign with the highest priority gets the time first. Then the campaign that is the most late gets it.
4. The adverts of a campaign play in turn. Two adverts of one customer do not play one after the other.

To use it, give the planner to `RundownMaker::set_spots()` with the category of the breaks. The slots of the kind `fill` with this category get the adverts of the campaigns first. The items of the category fill the time that is left, for example promotions of the station. Do not put the adverts of the campaigns in this category.

Before the first rundown, give the plays of the as-run log and of the saved rundowns to `CampaignPlanner::record()`. The planner does not start an advert that has no time before a hard start.

An advert belongs to the first campaign that has it on that day. Do not use one advert in two campaigns at the same time.

## Recordings

A station keeps a recording of its output for some weeks or months. A recorder of the program writes the files. `RecordingIndex` holds the time and the path of each file. It does not read or remove files.

- `add()` adds a file when it starts, and `extend()` changes its end. Thus a failure of the computer does not lose the file.
- `recordings()` and `clip_parts()` give the parts of the files for a clip. A time without a recording is also a part, with the recording 0.
- `keep()` protects the files of a time, for example for a complaint.
- `expired()` gives the files that are older than the keep time. The program removes each file, and then calls `remove()`.

## Inbox

A program gets the messages from the telephone, email, chat or web service, and gives them to `Inbox::receive()`. The library has no connection to these services.

A `Moderator` applies the rules of the channel. A blocked sender, a blocked word, a link or too many messages from one sender hold the message. The rules do not refuse a message: a person examines it.

A blocked word is found only as a full word. Capital letters, accents and punctuation make no difference. The rules do not find a word with changed letters, for example with a number in the place of a letter.

| State | Next states |
| --- | --- |
| `waiting`, `held` | `approved`, `refused` |
| `approved` | `used`, `refused` |
| `refused` | `approved` |
| `used` | None |

Thus no message goes on air before a person approves it. `Inbox::change()` keeps the name of the person and the time.

A service can send a message two times. The second message with the same outside key changes nothing.

The messages hold personal data. `remove_before()` removes the messages that are older than the keep time of the station. `remove_sender()` removes all the messages of one person.

## Stories and scripts

A `Story` is a text for a presenter, and a `Script` is the list of the stories of one program. A part in square brackets is a note, and the presenter does not read it. A note that ends with a time, such as `[Clip of the mayor 0:35]`, adds this time.

`read_time_ms()` counts the words and uses the speed of the presenter, which is usually 180 words for each minute. Two digits count as one word, and so do two characters of Chinese or Japanese. The time is an estimate.

`script_times()` gives the start of each story, the time that is too much, and the number of the stories that no editor approved.

Two persons can write the same story. `ScriptStore::save()` compares the revision. When a different person saved the story first, it gives `ErrorCode::conflict`, so that no text is lost. The database keeps the text in parts of 2000 bytes, because the largest text of a column is different on each back end.

## Triggers and commands

A `Trigger` connects an input to a `Command`. Air and Roll have the same list of commands, so one trigger starts the same kind of item in the two programs.

1. A driver gives the state of an input to `TriggerMap::update()`. The drivers are in the program or in `dc_control`.
2. The map gives the commands of this input.
3. The program gives each command to its `StationControl`.

| Command | Result |
| --- | --- |
| `next`, `play_media`, `play_source` | Cuts the item on air and starts a different one. The rundown continues after it |
| `show_graphic` | Shows a graphic over the item on air |
| `start_delay`, `dump_delay`, `leave_delay` | Controls the broadcast delay |
| `guest_on_air`, `guest_off_air` | Controls the guest of a line |
| `break_start`, `break_end` | Calls `send_marker()` of the program |
| `custom` | Calls `run_custom()` of the program |

A program derives a class from `StationControl`. The class must find an item in the library. Its other functions are optional: a program that does not have a part gives `ErrorCode::unsupported`.

- When the program starts, and when a device connects, give the present state of each input to `TriggerMap::set_level()`. If you do not do this, a contact that is closed starts its command.
- After a start, a trigger does nothing for its guard time, usually 250 ms. This stops the bounce of a contact.
- A cue tone and a network message have no state. Each one is a start.

## Broadcast delay

`DelayControl` gives the length of the delay at each time. The player of the program follows this value. The class has no audio and no video.

| State | Condition |
| --- | --- |
| `off` | No delay |
| `building` | The program plays slower, and the delay becomes longer |
| `full` | The delay has its target, usually 8 s |
| `leaving` | The program plays faster, and the delay becomes shorter |

`dump()` removes the newest part of the delay, which is not on air yet. The result is the time that the player must remove from its buffer. Then the delay builds again. `safe()` tells if one dump can remove all of its time.

The length is always a full number of ticks of the channel, so Roll does not divide a frame.

The as-run log has the times of the control, and not the times on air. During a delay, the listener hears an item later by the length of the delay.

## Guests

A `GuestList` holds the callers and the guests who connect. The server or the program makes the connection.

The states are `invited`, `waiting`, `ready` and `on_air`, in this order.

- A producer must examine each guest before the guest can go on air.
- A caller can go on air only when the delay is safe. `GuestRules` can permit it without a delay.
- A guest on air who loses the connection has 15 s to come back. The program mixes only the guests with `audible()`.

The list is in memory, and it is not in the database.

## Emergency alerts

**The library is not a certified alert system.** It does not receive the official signals, and it does not make them. A certified device does this. The program reads the device and gives each alert to `AlertLog::receive()`.

- An alert of the level `warning` or a higher level goes on air without a person. `AlertRules` can change this level. Examine the law of the country before you change it.
- A second copy of an alert with the same outside key does nothing.
- `next_alert()` selects the alert for the air: the highest level first, and then the oldest alert. An alert that expired does not start.
- A national alert stops each other alert on air.

| State | Next states |
| --- | --- |
| `waiting` | `approved`, `refused`, `cancelled` |
| `approved` | `on_air`, `refused`, `cancelled` |
| `on_air` | `aired`, `cancelled` |
| `refused` | `approved` |
| `aired`, `cancelled` | None |

The log keeps the times on air and the person. `emergency_report()` makes a report from it.

## Advert markers, cue tones and captions

`find_breaks()` finds the adverts in sequence. `encode_splice()` makes the SCTE 35 message for the start or the end of a break, and the program puts it into its stream. The library supports the command `splice_insert` for a full program. It does not read encrypted messages, and it ignores descriptors.

`cue_tones()` gives the frequencies and the times of a DTMF sequence. The program makes the audio, and also finds the digits in the audio. `CueToneReader` puts the digits into sequences for a `TriggerMap`.

`split_captions()` divides a text into lines of 32 characters, and divides the time by the number of characters. `to_webvtt()` and `to_srt()` make the files. The library does not make the caption data of a TV signal (CEA-608 and CEA-708).

## Reports

Each function gives a `dc::Report`. A writer of [dc_base](base.md) makes a CSV or a PDF file from it.

| Function | Contents |
| --- | --- |
| `as_run_report()` | All the entries of the as-run log |
| `proof_of_play_report()` | The adverts: planned, played, cut or not played |
| `campaign_report()` | The target, the plays, the cut plays and the plays that are left of each campaign |
| `royalty_report()` | The plays, the time on air and the performances of each recording |
| `alarm_report()` | The alarms, their answers and their notes |
| `emergency_report()` | The emergency alerts, their states and their times on air |

The times are local times with their offset from UTC. Thus the hour that occurs two times in autumn is clear.

`music_use()` counts the plays of each recording. A performance is one play to one listener. The number of performances is not known when one play has no number of listeners. The as-run log does not have the ISRC and the label, so the program gives them from its library.

`soundexchange_report()` makes the text file of a report of use for the statutory license of the United States ([37 CFR 370.4](https://ecfr.io/Title-37/Section-370.4)). It gives an error when performances are not known. It also counts the rows that a person must correct: a row needs an artist, a title, and an ISRC or an album with a label. Examine the file before you send it.

## Stores

`PlanStore` has the same functions for a program that works alone and for a program that works with a server. The base class checks the values. A derived class only reads and writes the rows. `LocalPlanStore` uses a database. A store for the Backline API is planned.

`save()` adds a row when its key is 0, and changes the row when it has a key. A row does not move to a different parent. `remove()` removes a row and all the rows below it.

`LocalPlanStore` uses `db::ChangeTracked`. Each write records the entity `channel` with the key of the channel. A program polls `db::ChangeReader`, and reads the plan again for each changed channel. Refer to [db.md](db.md). `DayLog` records the entities `rundown` and `as_run`, also with the key of the channel. `AlarmLog` records the entity `alarm`, `CampaignStore` the entity `campaign`, `RecordingIndex` the entity `recording`, `TriggerStore` the entity `trigger`, `AlertLog` the entity `alert`, and `ScriptStore` the entities `story` and `script`, each with the key of its row. `Inbox` records the entity `inbox` with the key of the channel.

## Tables

| Table | Contents | Parent |
| --- | --- | --- |
| `broadcast_channel` | The channels | None |
| `broadcast_show` | The shows | Channel |
| `broadcast_show_time` | The times and the repeat rules | Show |
| `broadcast_show_change` | The changes of single events | Show time |
| `broadcast_clockwheel` | The clockwheels | Channel |
| `broadcast_clock_slot` | The slots of the clockwheels | Clockwheel |
| `broadcast_show_wheel` | The clockwheel of a show | Show |
| `broadcast_channel_rules` | The rate, the clockwheel and the separation rules of a channel | Channel |
| `broadcast_category_weight` | The weights of the categories | Channel |
| `broadcast_rundown_item` | The rundowns | Channel |
| `broadcast_as_run` | The as-run log | None |
| `broadcast_alarm` | The alarms and their answers | None |
| `broadcast_campaign` | The campaigns | Channel |
| `broadcast_campaign_advert` | The adverts of the campaigns | Campaign |
| `broadcast_recording` | The index of the recordings | None |
| `broadcast_message` | The messages | Channel |
| `broadcast_story` | The stories | Channel |
| `broadcast_story_text` | The parts of the texts | Story |
| `broadcast_script` | The scripts | Channel |
| `broadcast_script_item` | The lists of the stories | Script |
| `broadcast_trigger` | The triggers and their commands | Channel |
| `broadcast_alert` | The emergency alerts | None |

## Benchmarks

`dc_broadcast_bench` measures a station with 24 or 168 show times, and with up to 10 changes for each one. On one x86-64 cloud CPU, a Release build gives these times for 168 show times:

| Operation | Time |
| --- | --- |
| Read a plan with 1,680 changes | 0.74 ms |
| Find the events of a week, no changes | 0.09 ms |
| Find the events of a week, 1,680 changes | 0.17 ms |
| Find the problems and the show on air in a week | 0.4 µs |
| Save a show time | 11 µs |

These times are from a different, slower computer of the same kind:

| Operation | Time |
| --- | --- |
| Make a rundown of 7 days (2,976 items) from 100,000 songs | 7.3 ms |
| Save a rundown of 24 hours | 0.9 ms |
| Add an entry to an as-run log of 150,000 entries | 22 µs |
| Read one day from an as-run log of 150,000 entries | 0.5 ms |
| Give new times to a day of 430 items, with 100,000 songs in the library | 1.0 ms |
| Make the summary of one day | 4.4 µs |
| Give a value to an alarm monitor | 7 ns |
| Write the start and the end of an alarm, with 10,000 alarms in the log | 49 µs |
| Make the as-run report of one month (13,000 entries) | 8.5 ms |
| Count the plays of one month | 1.7 ms |
| Select the adverts of one day (288 breaks) from 200 campaigns | 3.8 ms |
| Find the recordings of 2 hours in 90 days | 15 µs |
| Apply the rules to a message of 500 bytes, with 200 blocked words | 0.17 ms |
| Receive a message, with 100,000 messages in the inbox | 95 µs |
| Find the read time of a story of 100,000 bytes | 0.5 ms |
| Find the command of an input, with 500 triggers | 54 ns |
| Give the length of a broadcast delay | 9 ns |
| Make the captions and the WebVTT file of 100,000 bytes of text | 1.5 ms |
| Write and read an advert marker | 0.9 µs |
| Find the next alert, with 10,000 expired alerts that no person closed | 0.6 ms |

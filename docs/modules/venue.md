# dc_venue

`dc_venue` is layer 3 of core. It holds the plan of a night in a venue, which Floor and Vox share: the blocks of the night, the moments at a fixed time, and the handover from one program to the other. It also holds the singers of the night, and the rules that decide who is next. It selects and plays the filler music between the singers, and the songs of the guests in guest mode. It makes and runs the quiz. It uses `dc_base` and `dc_db`. It has no window: the screens are in [dc_venue_ui](venue_ui.md).

These functions are not for the audio thread, because they allocate and use the database.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/venue/night.hpp` | `Night`, `NightBlock`, `NightMoment`, `Handover`, `NightPlan` and the rules |
| `deckcast/venue/night_series.hpp` | `NightSeries` and `NightCalendar`: nights that repeat |
| `deckcast/venue/night_store.hpp` | `NightStore`: the plans and the series in the shared database |
| `deckcast/venue/singers.hpp` | `Singer`, `SingerSong`, `SingerList` and `TurnRule` |
| `deckcast/venue/singer_store.hpp` | `SingerStore`: the singers in the shared database |
| `deckcast/venue/venue_player.hpp` | `VenuePlayer`: the link to the sound of a program |
| `deckcast/venue/singer_player.hpp` | `SingerPlayer`: plays the songs of the singers |
| `deckcast/venue/song_pool.hpp` | `PoolSong`, `SongPool` and `WheelKey`: the songs for filler and guest mode |
| `deckcast/venue/song_source.hpp` | `SongSource`, `GuestSource`, `PlayLog` and the limits |
| `deckcast/venue/mix_player.hpp` | `MixPlayer`, `filler_state()` and `guests_select()` |
| `deckcast/venue/song_search.hpp` | `SongSearch`: the search in the songs for guests |
| `deckcast/venue/guest_store.hpp` | `GuestStore`, `GuestPhone`, `GuestMessage` and `Moderated`: the phones and their messages in the shared database |
| `deckcast/venue/guest_desk.hpp` | `GuestDesk`, `GuestPart` and its subclasses: the rules of the guest page |
| `deckcast/venue/quiz.hpp` | `QuizRound`, `QuizQuestion`, `QuizPlan` and `QuizTable`: the data and the points of the quiz |
| `deckcast/venue/quiz_source.hpp` | `QuizSongs`, `QuestionSource` and `make_questions()`: questions from songs |
| `deckcast/venue/quiz_store.hpp` | `QuizStore`: the quiz in the shared database |
| `deckcast/venue/quiz_host.hpp` | `QuizHost`: asks the questions of a round one after the other |
| `deckcast/venue/venue_store.hpp` | The base classes of the stores |

## Times

All times are in milliseconds since 1970-01-01 00:00 UTC. Thus a night can go past midnight or past a daylight saving change, and each block keeps its length. The program changes a time to local time when it shows it. The functions get the current time as a parameter and do not read a clock.

## Nights that repeat

A series makes a night again, for example each Friday. It has a model night, the time zone of the venue, and a repeat rule (an iCalendar `RRULE`, refer to [base.md](base.md)).

1. Plan the first night in the usual way.
2. Call `add_series(night, "Europe/London", "FREQ=WEEKLY")`. The store copies the night to a model night.
3. Call `planned_nights(from, to)` to show the nights that are not made yet, together with `nights(from, to)`.
4. Call `make_night(series, day)` before a person changes one of these nights, or before the night starts. The result is a usual night.

The series does not make the nights before they are necessary. Thus a change of the model night changes all the nights that are not made yet. The nights that are already made do not change. `nights()` does not give the model nights.

- Each time keeps its place on the clock of the venue, also after the clocks change. A block that is only in the hour that does not exist is left out.
- A series has one night on a local date. Two programs can call `make_night()` at the same time, and both get the same night.
- `skip_night()` removes one date from the series, for example a holiday. When a person removes a night that is made, the series does not make it again. `restore_night()` plans the date again.
- The new night gets the turn settings of the model night, but no singers.
- A change of the time zone keeps the UTC time of the model night. Correct the times of the model night after the change.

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

## Singers

A `SingerList` has the singers of a night in the order of the list, and their songs. A singer can have many songs. A singer who is away is held: the singer keeps the place but gets no turn.

`TurnRule::of(kind).turns(list, now)` gives all the turns that are planned, with their approximate times. Floor and Vox call the same function, so they show the same order.

| Rule | Order | Time between two singers |
| --- | --- | --- |
| `rotation` | Each singer in turn, one song each | The time to change the singer |
| `arrival` | The songs in the order of the requests | The time to change the singer |
| `between_tracks` | Each singer in turn | A number of DJ tracks, and the time to change the singer |

To add a rule, add a subclass of `TurnRule` and a value of `TurnKind`. The base class leaves out the held singers and calculates the times.

`SingerStore` keeps the list in the database. Each function locks the night, so two programs cannot start two songs or skip two singers at the same time. The second program gets `ErrorCode::conflict`.

- `start_song()` gives the turn to the next singer. When the host takes a different singer first, the turn does not change.
- `skip_turn()` moves only the next turn. The singer keeps the song.
- `put_back()` puts a song that stopped too early back in the list.
- `finish_song()` accepts only the program that played the song.

## Players

`VenuePlayer` is the base class of the players of Floor and Vox. The kit decides what plays and when, and the subclass plays it. The base class checks the order of the steps. It also keeps one value for each reason for a lower sound, for example when the host talks.

`SingerPlayer` connects a `SingerStore` and a `VenuePlayer`. It loads the file first, then takes the song in the list, then starts it. When a step fails, the song stays in the list. `update()` gives each finished song one time. The program then records the play in its own play history, so a song counts only in the program that played it.

`libs/venue/tests/player_contract.hpp` has the tests that each subclass of `VenuePlayer` must pass. Floor and Vox run these tests on their own players.

## Filler music and guest mode

Filler music plays between the singers. In guest mode, the guests select the songs when no DJ is in the booth. The two use the same parts:

1. The program makes a `SongPool` from a crate or a smart list.
2. A `SongSource` selects the next song. `GuestSource` is a subclass that plays the songs of the guests first.
3. A `MixPlayer` plays the songs on two players of the program. Near the end of a song it starts the next one on the other player.

```cpp
dc::venue::SongSource source(pool, log, limits, seed);
dc::venue::MixPlayer mix(source, deck_a, deck_b);
if (filler_state(singers, settings, block->starts_ms, now).play && !mix.song()) {
    auto song = mix.start({next_singer_bpm, {}}, now);
}
```

`MixPlayer` does not use the audio thread. The program matches the beats in its own player. `start()`, `update()` and `skip()` give each song that started. The program records it in its own play history, with a source name such as `filler`.

### How the source selects a song

- It leaves out the songs that played in the time `no_repeat_ms`, the songs that are too long, and the songs that the program blocked. Block the songs that a singer has in the list tonight.
- It uses the 16 songs that are nearest to the tempo of the song before, and selects one of them at random. 70 BPM and 140 BPM are the same tempo, because their beats match.
- Songs with a key that mixes well are better. The source looks for them in a range of about 4 percent of the tempo.
- The same artist does not play two times in sequence when there is a different one.
- When all the songs played recently, it plays the song that played the longest time ago. Thus a small pool does not make the room silent.

A file that does not open is left out for the rest of the night. A sound device that does not start is an error, because a different song does not help.

`PlayLog` is in memory. After a restart, fill it from the play history of the library.

### Guests

`GuestSource::pick()` gives a `PickAnswer`, so that the screen can tell the guest why a song is not accepted. A guest can select three songs in 30 minutes, if the settings do not change this. A song that a person removes still counts for the guest.

`guests_select()` tells if the block that has the room is a jukebox block. Thus guest mode starts and stops with the plan of the night, and stays on when the DJ is late. The lock of the screen with a PIN is in [app.md](app.md).

The list of the guests is in memory and in one program.

## Guest page

`GuestDesk` has the rules of the page that guests open on a phone. It has no network. The web page in [dc_venue_web](venue_web.md) and the staff page call it. The page has these parts, each a subclass of `GuestPart`:

| Part | Actions | Default limits |
| --- | --- | --- |
| `GuestSongs` | `ask()`, `vote()` | 1 song in 15 minutes. A vote has no limit. Refer to "Song requests" in [library.md](library.md) |
| `GuestSinging` | `sign_up()`, `withdraw()`, `turns_of()` | 2 songs in the list at one time |
| `GuestMessages` | `send()` | 3 messages in 10 minutes |
| `GuestQuiz` | `answer()` | 1 answer to each question |

The base class does the tests that are the same for each action: the hours of the part, a blocked phone, and a guest with no name. `hours()` has the switch of the staff and the times from the plan of the night. A vote needs no name.

Each action gives a `GuestReply`. Its `GuestAnswer` tells the page why something did not happen. An error is only for a fault, for example a database that does not answer.

- **Approval.** `GuestMessage` derives from `Moderated`. A new message always waits, and `can_show()` is false until a person approves it with `GuestStore::set_state()`. Give the state that the person sees, so that a message that a second person declined does not go on the screens.
- **Word filter.** A message with a blocked word or a link also waits, with its `problem`. The guest gets the usual answer, so that a guest does not try words one after the other. A name with a problem is refused, because the name of a singer goes on the screens with no approval.
- **Block.** `GuestDesk::block()` declines the messages of the phone and removes its requests and votes. Its singer stays: the host decides.
- **Personal data.** Call `GuestStore::forget(night)` and `RequestStore::remove_before(time)` some time after the night.
- **Settings.** `GuestSettings` has all that the staff can change. `bind()` connects it to the settings of a program, and `apply()` uses it for a `GuestDesk`. The hours from the plan do not change.
- **Songs.** The program makes the `SongPool` of the guests. Leave out the songs that the venue does not offer.

## Quiz

A quiz has rounds, and a round has questions with two to four answers. The host runs it in one program. The guests answer on their phones, and the page can be in the other program.

```cpp
const dc::venue::QuizSongs songs(songs_of_the_list);
const auto questions = dc::venue::make_questions(songs, options, seed);
auto round = store.add_round({0, night, 0, "Friday mix"}, questions);
dc::venue::QuizHost host(store, &player);
(void)host.ask_next(night, round.value(), now);
// 10 times each second:
auto step = host.update(now);
```

### Questions

`QuestionSource` is the base class. It selects three wrong answers and mixes them with the right one. Each subclass tells what the answer is.

| Kind | Question | Data of the song |
| --- | --- | --- |
| `title` | Name this song | The title |
| `artist` | Who sings this? | The artist |
| `year` | What year is this from? | The year |
| `lyric` | Finish the lyric | Two lines and their times |
| `film` | Which film used this song? | The film |
| `written` | The text of the host | None. A song is optional |

- The wrong answers come from songs of the same style and of years that are near. A song with fewer than three possible wrong answers gives no question of that kind.
- The years have the same distance. No year is after the newest similar song.
- The part of the song starts at `start_ms` (for example the chorus), or after a third of the song. The part of a lyric question stops before the answer.
- `RoundOptions::permits` refuses songs, for example songs that played in the last two hours.

### The way of a question

| State | What the guests see |
| --- | --- |
| `ready` | Nothing |
| `asked`, before `opens_ms` | "Get ready", with no question |
| `asked`, before `closes_ms` | The question and its answers |
| `asked`, after `closes_ms` | "The time is over". The right answer is still a secret |
| `shown` | The right answer and the points |
| `skipped` | Nothing. The question gives no points |

`QuizStore::set_question()` changes a question only in the state `ready`. A night has one question that is asked at a time. The start is some seconds after the click of the host, so that all the phones show the question together. The first answer of a phone counts. The store tests the time of the server, and not the time of the phone.

### Points

A right answer gives 1,000 points. When `faster_more` is on, the points go down in a line to 500 at the end of the time. An answer in the extra time that the host gives also gets 500. Only questions in the state `shown` count, so that the table does not tell an answer too early. Players with the same points have the same place.

- With `from_zero`, all the players start at zero with a round. The old points come back when the switch is off.
- The table does not have blocked phones. Thus a block also removes a player.

### Host

`QuizHost::update()` starts the song, shows the answer at the end of the time, and asks the next question after 8 seconds. `due_ms()` gives the time of the next step, so that a worker thread sleeps until then. `set_paused()` stops after the question. The song goes on after the answer, but not after a lyric question. The host does not stop a song of a singer or a DJ. Quiz songs do not count as plays, so do not record them in the play history. Do not tell them to the guest page with `song_started()`, because this gives the answer.

## Changes from other programs

The stores use `db::ChangeTracked`. Each change records the ID of the night in the change log of the database, with the entity `night`, `singers`, `guests` or `quiz`. A change of a series has the entity `series` and the ID of the series. A program polls `db::ChangeReader`. It calls `plan()` again for `night`, `list()` again for `singers`, and `planned_nights()` again for `night` and `series`. Refer to [db.md](db.md).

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
| `venue_singer` | The singers of a night |
| `venue_song` | The songs of the singers and their states |
| `venue_turns` | The settings of the turns of a night |
| `venue_series` | The series, with their model nights |
| `venue_series_night` | The nights of a series that are made or skipped |
| `venue_phone` | The phones of the guests in a night |
| `venue_message` | The messages of the guests and their states |
| `venue_quiz_round` | The rounds of the quiz |
| `venue_quiz_question` | The questions, their answers and their states |
| `venue_quiz_answer` | The answers of the phones |

The schema has one text for all back ends (`db::PortableSchema`). A night removes its rows with foreign keys. The stores remove the handovers of a block, the songs of a singer, and the questions of a quiz round, because SQL Server refuses a second cascade path.

## Benchmarks

`dc_venue_bench` measures a read of a plan, the search for the current block, `move_rest()` and a handover, for nights of 10 and 100 blocks. A usual night has 5 to 20 blocks. It also measures the turns, a read of the list and the start of a song, for 40 and 400 singers with three songs each. A busy night has about 40 singers. For the series, it measures the planned nights of eight weeks and `make_night()`.

It also measures the choice of the next song, for 10,000, 100,000 and 1,000,000 songs. The choice uses an index of the tempo. A read of all the songs needs the time below (one computer, release build):

| Songs | With the index | Read of all songs |
| --- | --- | --- |
| 10,000 | 0.04 ms | 0.12 ms |
| 100,000 | 0.08 ms | 1.3 ms |
| 1,000,000 | 0.07 ms | 20 ms |

The index is made one time for each pool. This takes about 18 ms for 100,000 songs.

For the quiz, it measures one question with its wrong answers. The songs have an index of the style and the year. A read of all the songs needs the time below (one computer, release build):

| Songs | With the index | Read of all songs |
| --- | --- | --- |
| 10,000 | 1.3 µs | 65 µs |
| 100,000 | 1.3 µs | 780 µs |
| 1,000,000 | 1.7 µs | 17 ms |

A round of 10 questions takes 0.5 ms for 1,000,000 songs. An answer of a phone takes 0.05 ms in a SQLite file. The table of the points for 200 players and 30 questions takes 0.13 ms.

# dc_venue_ui

`dc_venue_ui` is layer 5 of core and the screen library of the `venue` kit. It holds the screens that Floor and Vox share. It uses `dc_venue` for the rules and the data, and `dc_app` and `dc_ui` for the window.

This version has the page of the night, the page of the filler music, the two screens of guest mode, the page of the screens in the room, the staff page for the phones of the guests, and the page of the quiz host.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/venue_ui/night_page.hpp` | `NightPage`: the page of the night. `HandoverStatus`, `handover_status` and `handover_edit` |
| `deckcast/venue_ui/night_timeline.hpp` | `NightTimeline`: the blocks of a night on one line |
| `deckcast/venue_ui/night_link.hpp` | `NightLink`: reads and writes the shared database on a worker thread |
| `deckcast/venue_ui/filler_page.hpp` | `FillerPage`: the filler music and its rules. `FillerOptions` and `filler_text` |
| `deckcast/venue_ui/guest_mode_page.hpp` | `GuestModePage` for the staff and `GuestScreen` for the guests. `GuestModeOptions` |
| `deckcast/venue_ui/guest_page.hpp` | `GuestPage`: the staff page for the phones of the guests. `GuestLink`, `GuestStores` and `GuestInbox` |
| `deckcast/venue_ui/message_rota.hpp` | `MessageRota`: the time of each approved message on the screens |
| `deckcast/venue_ui/quiz_page.hpp` | `QuizPage`: the page of the quiz host. `QuizLink` runs the quiz on a worker thread |
| `deckcast/venue_ui/quiz_picture.hpp` | `quiz_picture()`: the picture of the quiz for all the screens at a given time |
| `deckcast/venue_ui/quiz_screen.hpp` | `QuizScreen`: sends the picture of the quiz to the screens of the room |
| `deckcast/venue_ui/screens_page.hpp` | `ScreensPage`: adds the screens of the room, selects what they show and sends messages |
| `deckcast/venue_ui/screen_preview.hpp` | `ScreenPreview`: a small picture of what a screen shows |
| `deckcast/venue_ui/screens_link.hpp` | `ScreensLink`: reads and changes the screens on a worker thread |
| `deckcast/venue_ui/venue_program.hpp` | `VenueProgram` and `VenueWindow`: the frame of Floor and Vox |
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

## Filler music

`FillerPage` shows the song that plays, the next singer, and the rules. The program plays the music with `venue::MixPlayer`, and calls `show()` each second. The page calls `Actions::skip` for the next song, and `Actions::save` after each change of a setting.

`FillerOptions::bind()` connects all the settings to a `SettingsMap`. The page keeps a value from the file that is not in its lists.

`MixPlayer` does not use `lower_db` and `come_back_ms`. The program uses them with `VenuePlayer::lower()` when the host talks.

## Guest mode

1. The staff opens `GuestModePage` and selects "Start guest mode". The button needs a PIN and a song list that is not empty.
2. The program calls `lock_screen()` of its window and shows a `GuestScreen` in `lock_changed()`.
3. A guest searches for a song and adds it. The screen tells the guest why a song is not accepted.
4. The staff types the PIN to leave guest mode.

All the persons at one screen are one guest for the limits, because the program cannot tell them apart. Change the limits for a busy room.

The program must obey `max_volume` and `with_plan`. For `with_plan`, use `venue::guests_select()`. Make a new `GuestScreen` when the song pool changes.

## Guest page on phones

`GuestPage` is the staff side of [dc_venue_web](venue_web.md). It has the switches of what guests can do, the address with a QR code, the messages that wait, and the limits.

The pages of Floor and Vox do these steps in `VenueWindow`.

1. Give the page two stores that no other part of the program uses: a `GuestStore` and a `RequestStore`.
2. In `save()`, save the settings and apply them to the site: `site.change([&](GuestDesk& desk) { settings.apply(desk); })`. `GuestSettings::write()` saves the settings with the blocked words, and `GuestSettings::read()` reads them.
3. Call `show_night()` when the night changes, and `show_address()` when the server starts or stops. Use the IP address of the computer, because many phones do not find a computer by its name.
4. Call `tick()` and `show_phones(site.phones_now())` each second.

Rules for the messages:

- A message goes on the screens only after a click on "Show". "Take off the screens" removes it.
- A message with a blocked word or a link is hidden, with its name. The staff must read it before "Show" works.
- `MessageRota` shows each approved message for 20 seconds, one after the other. A program that starts again does not show the old messages again.
- The selection stays on the same message when the list changes.
- When two persons answer the same message, the first answer stays, and the second person sees a notice.
- "Block phone" asks first. The messages and the song requests of the phone go away, and its songs to sing stay.

## Quiz

`QuizPage` is the page of the person who runs the quiz. The rules and the points are in [dc_venue](venue.md#quiz).

```cpp
page_ = std::make_unique<dc::venue_ui::QuizPage>(
    root, pages.add_page(), post, std::move(quiz_store).value(),
    dc::venue_ui::QuizPage::Options{.now = now_ms, .phones_on = phones_on, .block = block});
```

| Part | Contents |
| --- | --- |
| Rounds and questions | The questions of a round with their right answers. The dialogs add, change and remove rounds and questions |
| Questions from your music | Makes questions from the songs of the program. The page shows it only when `Options::songs` is set |
| On the screens now | The picture of the screens, the answers of the guests, and the buttons of the host |
| Players | The players with their places and points |

1. Give the page a `QuizStore` that no other part of the program uses.
2. Call `tick()` each 0.1 seconds while `view().hosting` is true, and each second at other times. An open question needs a correct start and end.
3. Give `picture()` to `QuizScreen::update()` after each tick. It sends only the changes to the screens.
4. Call `MessageRota::set_held()` with `QuizScreen::active()`. A message of a guest then waits for the end of the quiz, and gets its full time after it.

- The program that starts a round runs its steps. The other program shows the same quiz, and can end a question when the first program stops.
- The page shows the right answer to the host at all times. Do not show the page on a screen of the room.
- The numbers of the answers come on the screens together with the right answer.
- "Remove the player" blocks the phone. It asks first.
- A question that nobody ends goes off the screens 60 seconds after its time.

| Time | What the screens show |
| --- | --- |
| 8 seconds before the first question, 3 seconds before the others | A count-down |
| The time of the question | The question, its answers and the time |
| 8 seconds after it | The right answer and the numbers of the answers |
| 30 seconds after the last answer of the round | The winner |

In a pause, the right answer stays for 20 seconds. Then the screens show their usual pictures.

## Screens in the room

`ScreensPage` controls the screen players of the venue. The rules and the connection are in [dc_venue_screens](venue_screens.md). A build without the network (`DC_WITH_NET=OFF`) does not have the page.

```cpp
service_ = std::move(dc::venue_screens::ScreenService::start(settings)).value();
page_ = std::make_unique<dc::venue_ui::ScreensPage>(
    root, pages.add_page(), post, service_->screens(),
    dc::venue_ui::ScreensPage::Options{.shows = {ScreenShow::song, ScreenShow::black}, .now = now_ms});
```

1. Give the choices that the program can show. A program without `ScreenShow::song` has no layouts and no test song.
2. Call `tick()` each second, also when a different page shows, because it ends the messages.
3. Destroy the page before the service.

| Part | Contents |
| --- | --- |
| Screens in the room | A picture, the name, the state and the choice of each screen. "Change" opens the layout and removes the screen |
| Buttons for all the screens | The same choice for all, black, the names for 10 seconds, and the test song |
| Message to the screens | One or two lines for one screen or for all, with an end time |
| For all the screens | The venue name, the video and the second video |

- The staff adds a screen with the code that it shows. A wrong code opens the dialog again with the reason.
- A new screen shows its name for 10 seconds, because it can have no other picture yet.
- The page shows only the number of the new screens, not their names, because a computer on the network can send any name.
- The picture is a sample. It shows the places of the zones and does not play the video.

## Program frame

`VenueProgram` is the `Application` of Floor and Vox, and `VenueWindow` is their main window. A program gives only its `VenueProgramInfo`: the name, the two ports and the choices for the screens.

1. The program opens the shared database (`db::find_profile()`) for the nights and the guests, and the `ScreenService` in `user_data_folder()/<program>/screens`. When a part cannot start, the window opens and its page shows the reason.
2. The window has the pages Night, Guests, Quiz and Screens, the usual commands of a program and the lock of the screen. A program derives `VenueWindow` to add its pages.
3. The status bar shows the address that a person types on a screen when the network blocks the search.

| Port | Vox | Floor | Option | Use |
| --- | --- | --- | --- | --- |
| Screens | 8650 | 8651 | `--port N` | HTTPS with the certificate of the program. It gives all the routes |
| Phones | 8660 | 8661 | `--guest-port N` | HTTP. It gives only the guest page |

The phones use the present night (`NightView::tonight()`), and not the night on the screen, because the staff also plans the next nights there. The night opens for the phones one hour before its start. At this time, the program also makes the planned night of a series. The settings of the staff are in `guests.json` in the settings folder of the program.

## Threads

`NightLink`, `GuestLink` and `QuizLink` are `StoreLink` classes. `NightLink` does all the database work on a worker thread, and the edits run in the order of the calls. Refer to [db.md](db.md). `ScreensLink` is a `StoreLink` that reads the screens at each poll. The page of the night reads the plan again only when a program changed a night or a series, or after ten minutes. When the connection is lost, the page shows one notice until the connection is back.

## Tests

The tests use the page of Floor and the page of Vox on one database. The golden images are in `libs/venue_ui/tests/golden`. To make new ones, run the tests with `DC_UI_UPDATE_GOLDEN=1` and check the pictures.

## Benchmarks

`dc_venue_ui_bench` measures the sentences of one tick, one tick with a poll of the database, and the picture of the full page. It also measures a search of the guest screen in 10,000 and 100,000 songs, and one tick and the picture of the page with 8 screens, and one tick and the picture of the quiz page with 200 players.

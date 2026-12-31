# dc_venue_screens

`dc_venue_screens` is layer 3 of core and part of the `venue` kit. It decides what each screen of a venue shows, keeps the choices of the staff, and sends the pictures to the screen players. Floor and Vox share it. It has no window code: the page is `ScreensPage` in [dc_venue_ui](venue_ui.md).

It uses `ScreenDesk` of [dc_server](server.md) for the pairing and the connection, and the zones and layouts of [dc_client](client.md). It needs `DC_WITH_NET=ON`. The web server needs `DC_WITH_SERVER=ON`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/venue_screens/screen_service.hpp` | `ScreenService`: starts all the parts for one program. `service_name()` |
| `deckcast/venue_screens/room_screens.hpp` | `RoomScreens`: the screens, their choices, the messages and the song. `RoomView` |
| `deckcast/venue_screens/screen_show.hpp` | `ScreenShow` and `ScreenChoice`: what one screen shows. `screen_zones()` makes the zones |
| `deckcast/venue_screens/screen_store.hpp` | `ScreenStore`: the choices in the database |

## Start the service

```cpp
dc::venue_screens::ScreenServiceSettings settings;
settings.folder = data_folder / "screens";
settings.name = dc::venue_screens::service_name("Vox");  // "Vox on BAR-PC"
settings.product = "vox";
settings.port = 8650;
settings.first = {ScreenShow::song, {}};
auto service = dc::venue_screens::ScreenService::start(settings);
```

`start()` makes the folder, the certificate and the database, opens the port, and tells the network about the program. A process can have only one web server. To add routes of a different part, give `add_routes` to `start()`. For a part that needs no certificate, such as the guest page, also set `plain`. `ScreenService::offline()` makes the same service in memory with no port, for a picture of the program and for tests.

| Program | Port | First choice |
| --- | --- | --- |
| Vox | 8650 | `song` |
| Floor | 8651 | `video` |

## What a screen shows

The first line that applies gives the picture:

1. The name of the screen, after `show_names()`.
2. Black, after `set_black(true)`.
3. A message for this screen, then a message for all the screens.
4. The quiz of `set_quiz()`. A screen with the choice `black` does not show it.
5. The choice of the staff.

| Choice | Content |
| --- | --- |
| `song` | The video of the room and the lyrics, in one of the karaoke layouts |
| `lyrics` | Only the lyrics |
| `video` | Only the video of the room |
| `playing` | The text of `set_playing()` |
| `name` | The venue name |
| `black` | Nothing |

When the content of a choice is not there, the screen shows the venue name.

## Give the song to the screens

The program calls these functions of `RoomScreens` from the thread of its player. They are fast and do not use the disk.

| Function | Use |
| --- | --- |
| `set_lyrics()` | The lyrics, the CD+G file or the karaoke video of the song, and the files of the next song |
| `set_song()` | The position when the song starts, stops or jumps |
| `set_playing()` | The text for the choice `playing` |
| `set_quiz()` | A question or a text of the quiz. `QuizScreen` in [dc_venue_ui](venue_ui.md) makes it |

`start_test()` plays a test song of 60 seconds with no sound. A song of the program ends it.

## Database

`ScreenStore` has its own schema module, `venue_screens`, in the file `screens.db`. Floor and Vox have different files, because they control different screens.

| Table | Contents |
| --- | --- |
| `venue_screen` | The choice of each screen. The key is the name of the screen, so a new device with the same name gets the same choice |
| `venue_screen_room` | The venue name, the video and the second video |

## Threads

The functions with a `Result` use the database or a file. Call them from one worker thread. All the other functions are safe on each thread. `RoomScreens` compares each picture with the last one, and sends only the pictures that changed.

## Tests

The tests use fake connections. `ScreenService.ControlsAScreen` uses an encrypted connection. It is skipped when the Drogon package has no TLS.

## Benchmarks

`dc_venue_screens_bench` measures the view and a new message with 16 screens.

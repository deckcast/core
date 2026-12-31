# dc_venue_web

`dc_venue_web` is layer 3 of core, in the `venue` kit. It is the web page on which guests ask for songs, vote, sign up to sing, send messages to the screens and play the quiz. A guest opens it on a phone, with no app and no sign-in.

It uses `dc_venue` for the rules and `dc_server` for the routes. A program with no network (`DC_WITH_NET=OFF`) does not have this library.

## Use

`GuestService` has all the parts for a program: the stores, the songs, the rules and the page.

```cpp
dc::venue_web::GuestService::Options options;
options.app = "vox";
service_ = std::move(dc::venue_web::GuestService::open(database, std::move(options))).value();
service_->apply(settings);                                // The settings of the staff.
service_->add_routes(api.router);                         // The service must live longer than the server.
service_->site().set_night(tonight.id, tonight.venue);    // With the night 0, the page is closed.
```

- A part with no songs is off, also when the staff turns it on. `has_songs()` and `has_songs_to_sing()` tell it.
- Give the server a [port with plain HTTP](server.md#a-second-port-with-plain-http), because a phone does not know the certificate of the program. `guest_address()` gives the address for the QR code.

A program with its own stores can use `GuestSite` without the service:

```cpp
dc::venue_web::GuestSiteOptions options;
options.venue = "The Anchor";
dc::venue_web::GuestSite site({desk, requests, singers, quiz, songs, songs_to_sing}, options);

dc::server::Api api;
site.add_routes(api.router);
auto server = dc::server::make_web_server(std::move(api), server_options);
```

The page is at `/tonight`. The site must live longer than the server, and the pools must not change while the site exists.

- `song_started()` and `song_ended()` tell the guests what plays. The songs also go into "Played tonight".
- `change()` changes the rules or the hours, and `set_night()` changes the night, while the server runs. These functions do not wait for a request that uses the database. The change applies before the next request.
- The staff page is `GuestPage` in [dc_venue_ui](venue_ui.md).
- `phones_now()` gives the number of phones that have the page open.

The stores of the site are for one thread at a time, and the site has the lock. Do not use the same store objects in the window of the program. Open the database a second time for the staff page.

## Routes

All the routes are below `/tonight`. An action has a JSON body, and its reply has `answer` (refer to `GuestAnswer` in [venue.md](venue.md#guest-page)), `id` and `wait_ms`.

| Route | Function |
| --- | --- |
| `GET /tonight`, `/guest.css`, `/guest.js` | The files of the page. They are in the library, so there is no folder with web files |
| `GET /state` | What the phone shows: the parts, the song that plays, the requests with their votes, and the turns of the guest |
| `GET /songs?part=songs&find=text` | At most 50 songs. `part=singing` searches the songs to sing |
| `POST /name` | `{"name": "Maya"}` |
| `POST /songs` | `{"track": 12}`: asks the DJ |
| `POST /votes` | `{"request": 3}` |
| `POST /singing`, `DELETE /singing/{id}` | `{"track": 12}`: adds or removes a song to sing |
| `POST /messages` | `{"text": "Happy birthday"}`: waits for the staff |
| `POST /quiz` | `{"question": 5, "choice": 1}`: the index of the answer |

The page reads the state every 5 seconds, and not when it is in the background. During a quiz it reads the state every second, and also at the start of a question.

`quiz` in the state is null when no quiz runs. The page then does not show that part. The state has the question only after it opens, and the right answer only after the host shows it. Thus a guest cannot find the answer in the data of the browser.

## Safety

- **No access to the program.** The routes give only the data of the page. No route gives a file, a setting, or the name of a different guest.
- **Key of a phone.** The server makes a random key of 32 bytes in a cookie. The script of the page cannot read it, and the browser does not send it from a different site. Set `https` when the server uses HTTPS.
- **Only looking.** A phone gets a row in the database at its first action. A phone that only looks costs nothing.
- **Limits.** One address can add 5 new phones in 15 minutes, because a person can remove the cookie. Behind a proxy, all the phones have one address: use a larger `new_phones` then.
- **Texts.** The page shows the texts of other persons as text only. The Content-Security-Policy header permits only the script of the server.

## Benchmarks

`dc_venue_web_bench` measures the state for one phone with 50, 200 and 1,000 phones, and a search. With 1,000 phones, a state takes about 0.5 ms. These phones ask 200 times a second, which is about 10 percent of the time of the lock. During a quiz, each phone asks every second. This is 6 percent of the time for 200 phones, and 50 percent for 1,000 phones. All the phones share the lists, which come from the database once a second.

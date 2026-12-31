# dc_client

`dc_client` is layer 3 of core, in the `connection` kit. It connects a program to a DeckCast server, for example Keep or Backline. It also connects a screen to its program, for example Floor or Vox. It uses `dc_base` and `dc_net`. nlohmann/json and the crypto library of OpenSSL are private dependencies. A program that uses only `dc_client` does not get a web server.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/client/server_link.hpp` | `ServerLink`, `LinkSettings`, `LinkState` and `ApiRequest` |
| `deckcast/client/live_link.hpp` | `LiveLink`, `LiveSettings` and `LiveEvents`: messages in the two directions |
| `deckcast/client/shared_clock.hpp` | `SharedClock`: the time of the server |
| `deckcast/client/pairing.hpp` | `PairingCode` and `pair_with_server`, and the messages and proofs of a pairing |
| `deckcast/client/program_search.hpp` | `find_programs`, `ProgramInfo` and `to_service`: the programs on the local network |
| `deckcast/client/screen_link.hpp` | `ScreenLink`: the complete connection of a screen |
| `deckcast/client/screen_message.hpp` | `ScreenLayout`, `SongTime` and `ScreenState`: the messages between a program and its screens |
| `deckcast/client/karaoke_layout.hpp` | `karaoke_zones` and `karaoke_places`: the four usual layouts of a video and the lyrics |
| `deckcast/client/screen_lyrics.hpp` | `lyrics_from_lrc`: the lyrics of a screen from an LRC text |
| `deckcast/client/slow_key.hpp` | `slow_key`, `same_secret` and `random_hex`: keys from passwords and codes, and random texts |
| `deckcast/client/reconnecting.hpp` | `Reconnecting`: a mixin that connects again after each failure |
| `deckcast/client/api_error.hpp` | `http_status`, `api_code`, `error_body` and `read_error`: the form of the errors, which the servers use too |

These functions are not for the audio thread and not for the UI thread, because they wait for the network. `state()` and `message()` are safe on the UI thread.

## Link

`ServerLink` adds the address, the prefix `/api/v1` and the token to each request.

```cpp
dc::client::ServerLink keep({true, "https://keep.station.lan:8640", token}, dc::net::make_curl_client({}));
if (keep.check() == dc::client::LinkState::online) {
    auto jobs = keep.send({"GET", "/jobs"});
}
```

- `check()` sends `GET /status` and keeps the state: `off`, `online` or `offline`. It waits 5 seconds at most. `message()` gives the name and the version of the server, or the cause of the failure.
- `send()` gives a response with a status below 400. A different status gives the error of the server.
- `exchange()` gives each response, for requests that use the status, for example a resumed upload.
- `download()` writes a large body to a file.
- A link that is off gives `unsupported`. A server that does not answer gives `io`.

A program continues its work when the server is away. The link does not keep requests for later.

A link to one kind of server is a derived class. It adds the requests of that server, and replaces `read_status()` to refuse the wrong kind of server.

## Live link

`LiveLink` keeps a WebSocket connection to a server on a thread of its own. The server can send a message at each time, and the program can answer.

```cpp
dc::client::LiveSettings settings;
settings.url = paired.url;
settings.token = paired.token;
settings.server_key = paired.server_key;
dc::client::LiveLink link(settings, {show_message, show_state});
link.start();
```

- **Connection lost.** The link connects again by itself. The waits start at 0.5 s and double up to 15 s. Each wait has a random part, so that 100 screens do not come back at the same moment. A server that sends nothing for 8 s is away.
- **State.** The link is `online` when the first clock reply arrives. A server can close a connection after the handshake, for example for a wrong token, so an open connection is not sufficient.
- **Messages.** `send()` keeps no messages for later. When the link comes back, the server sends the complete state again.
- **Events.** The events run on the thread of the link. Do not call `stop()` from an event.
- **Token refused.** `close_code()` gives 4401 when the server does not accept the token.
- **New address.** `move_to()` changes the address for the next try.

## Shared clock

The link compares its clock with the clock of the server each 2 s. Screens that use the time of the server start a picture together.

`SharedClock` uses the comparison with the shortest time in the network of the last 8. `accuracy()` gives its largest error. The clock moves at most 1 ms in each second, so a video does not jump. A difference over 1 s, for example after a restart of the server, changes the clock at once.

The time is not the time of day. It is a count of nanoseconds that never goes back while the server runs.

## Pairing

A new screen has no token and does not know the key of the server. The pairing gives it the two values.

1. The screen shows a code, for example `K7QM-3XPD`. The code is valid for 5 minutes. After five wrong answers the screen makes a new code.
2. The screen connects with TLS. It accepts each certificate and keeps the fingerprint of its key. It sends its ID, its name, a random text (nonce) and a proof.
3. A person types the code in the program. The program compares the proof of each waiting screen with this code.
4. The program sends the token and its own proof. The screen tests this proof before it uses the token.

The code never goes through the network. A proof is an HMAC. Its key comes from the code and the nonce (scrypt, about 0.1 s for each try). The proof includes the fingerprint of the server key. Thus a computer between the two sides gives a wrong proof, because its key is different.

After the pairing, the screen accepts only the key that it remembers. `CurlClientOptions::pinned_key` does the same for downloads.

## Screens

A screen is a player with no keyboard. `ScreenLink` does all its work with the program. `ScreenDesk` of [dc_server](server.md#screens) is the other side.

```cpp
dc::client::ScreenLinkSettings settings;
settings.memory = "/data/program.json";
dc::client::ScreenLink link(settings, {show_code, hide_code, show_layout, move_song, show_state});
link.start();
```

1. **Search.** A new screen searches for programs each 10 s, and offers its code to all that it finds, 8 at most. `ScreenLinkSettings::address` is for a network that blocks the search.
2. **Pairing.** The first program that knows the code gets the screen. The other offers end.
3. **Memory.** The file keeps the ID of the screen, the address, the key and the token. Only the user of the player can read it. After a restart, the screen connects with no code.
4. **Work.** The program sends layouts and the time of the song. The screen sends its state.
5. **Program lost.** The picture stays and the song continues. After 5 s, the screen searches for the key of its program, because the address can be a new one.
6. **Removal.** When the program removes the screen, the screen forgets the program and shows a new code.

A screen has one program at a time.

### Messages

All the messages are JSON. A screen ignores a message, a zone content or a value that it does not know. Thus a new program can control an old screen. A message with a mistake has no effect.

**Layout** (program to screen): the complete picture. It replaces the one before it.

```json
{"type": "layout", "number": 7, "zones": [
  {"area": [0, 0, 1, 1], "grow": true,
   "content": {"kind": "video", "video": {"stream": "udp://239.1.1.1:5000"}, "backup": {"screen": "Loop.mp4"}}},
  {"area": [0.65, 0.5, 0.35, 0.5], "anchor": "bottom-right", "margin": 0.03, "shape": 2.4, "grow": true,
   "content": {"kind": "lyrics", "lines": [{"end": 2.0, "words": [[1.0, "Hello"], [1.5, "world"]]}]}}]}
```

| Value of a zone | Meaning |
| --- | --- |
| `area` | Left edge, top edge, width and height, as parts of the screen |
| `anchor` | Where the picture is in the area: `center`, `top-left`, `top-right`, `bottom-left` or `bottom-right` |
| `margin` | The space to the corner of the anchor, as a part of the screen height |
| `shape` | Width / height for a content that can have any shape. With no value, it fills the area |
| `grow` | The zone fills the screen while no other zone with this mark has a picture |

The zones go from the bottom to the top, 16 at most. A picture keeps its shape. A layout with no zones is a black screen.

A layout can also have `prepare`: a list of files that a later layout needs, for example the video of the next song. The screen copies them early.

| `kind` | Values |
| --- | --- |
| `video` | `video`, and `backup` for the time when the video is lost |
| `song-file` | `file`: a karaoke video or a `.cdg` file that follows the song |
| `lyrics` | `lines` with their words and times. The screen draws them |
| `text` | `title` and `text` |
| `question` | A quiz question: `title`, `text`, up to 4 `choices`, and `opens` and `closes` on the [shared clock](#shared-clock). Before `opens`, the screen shows only the title and a count-down. `right` is the index of the right answer and `counts` the number of guests for each answer. While `right` is absent, the answer is a secret |

A video or a file has one of three places:

| Place | Value |
| --- | --- |
| `stream` | An address with `udp`, `rtp`, `srt`, `http` or `https` |
| `program` | The ID of a file that the program lends. The screen copies it from `/api/v1/screens/files/<ID>` first |
| `screen` | The name of a file on the card of the screen. A folder is not permitted |

**Song** (program to screen): `{"type": "song", "position": 12.5, "at": 1790000000123456789, "speed": 1}`. `at` is the time of the [shared clock](#shared-clock) when the song had this position. The program sends it when the song starts, stops or jumps. All the screens then calculate the same position.

**State** (screen to program): the number of the layout, the version, the size, the frames in a second, the frames that came too late, the temperature, the load and the problems. A screen sends it each 10 s and after a change.

## Errors

The servers write an error as a status and a JSON object: `{"code": "not_found", "message": "The asset does not exist."}`.

| `dc::ErrorCode` | `code` | Status |
| --- | --- | --- |
| `invalid_argument` | `invalid_argument` | 400 |
| `parse` | `parse` | 400 |
| `not_found` | `not_found` | 404 |
| `conflict` | `conflict` | 409 |
| `unsupported` | `unsupported` | 501 |
| `io` | `io` | 500 |
| `internal` | `internal` | 500 |

`read_error()` reads the object back. When the body has a different form, for example a page of a proxy, it makes the error from the status.

## Tests and benchmarks

`screen_message_test` reads each message after a cut at each place and after changes of single bytes. `screen_link_test` uses the loopback interface. The complete way with a pairing and an encrypted connection is in `screen_desk_test` of `dc_server`.

`dc_client_bench` measures the write and the read of a layout with 100 lines of lyrics (0.3 ms and 0.5 ms on one CPU of a server), and of the time of the song (0.003 ms).

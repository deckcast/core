# dc_client

`dc_client` is layer 3 of core, in the `connection` kit. It connects a program to a DeckCast server, for example Keep or Backline. It uses `dc_base` and `dc_net`. nlohmann/json and the crypto library of OpenSSL are private dependencies. A program that uses only `dc_client` does not get a web server.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/client/server_link.hpp` | `ServerLink`, `LinkSettings`, `LinkState` and `ApiRequest` |
| `deckcast/client/live_link.hpp` | `LiveLink`, `LiveSettings` and `LiveEvents`: messages in the two directions |
| `deckcast/client/shared_clock.hpp` | `SharedClock`: the time of the server |
| `deckcast/client/pairing.hpp` | `PairingCode` and `pair_with_server`, and the messages and proofs of a pairing |
| `deckcast/client/slow_key.hpp` | `slow_key` and `same_secret`: keys from passwords and codes |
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

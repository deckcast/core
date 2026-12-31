# dc_net

`dc_net` is layer 3 of core. It sends HTTP requests and gets metadata from web services: MusicBrainz, the Cover Art Archive, Discogs, LRCLIB and AcoustID. It also has a WebSocket client and a search for programs on the local network. It uses `dc_base`. libcurl sends the requests and nlohmann/json reads the responses. Both are private dependencies: the public headers do not include their headers.

The build option `DC_WITH_NET` is ON by default. Set it to OFF to build core without `dc_net` and without libcurl. Then `dc_client`, `dc_server`, `dc_object` and `dc_obs` are not built, because they use `dc_net`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/net/http.hpp` | `HttpRequest`, `HttpResponse`, `HttpClient`, `DownloadOptions`, `DownloadResult`, `part_file`, `make_curl_client`, `url_encode`, `query_string`, `RateLimiter`, `RetryPolicy` and `send_with_retry` |
| `deckcast/net/acoustid.hpp` | `AcoustIdClient`, `AcoustIdOptions`, `AcoustIdResult`, `AcoustIdRecording`, `AcoustIdLink`, `AcoustIdKeyState`, `acoustid_needs_user` and `parse_acoustid_lookup`: find songs by their fingerprints, and connect the AcoustID account of the user |
| `deckcast/net/metadata.hpp` | `DiscToc`, `TrackInfo`, `MediumInfo`, `ReleaseInfo`, `musicbrainz_disc_id`, `musicbrainz_toc_string`, `toc_match`, `rank_releases` and `parse_duration` |
| `deckcast/net/musicbrainz.hpp` | `ReleaseQuery`, `RecordingMatch`, `MusicBrainzClient` (with the Cover Art Archive), `CoverImage` and `parse_musicbrainz_release` |
| `deckcast/net/discogs.hpp` | `DiscogsClient`, `parse_discogs_release` and `discogs_clean_name` |
| `deckcast/net/lyrics.hpp` | `LrclibClient`, `Lyrics`, `LyricLine`, `LyricWord` and `parse_lrc` |
| `deckcast/net/websocket.hpp` | `WebSocket`, `WebSocketOptions` and `connect_websocket` |
| `deckcast/net/datagram_socket.hpp` | `DatagramSocket`, `Endpoint`, `LocalInterface`, `local_interfaces`, `outgoing_address`, `ipv4_text` and `parse_ipv4`: UDP messages on the local network |
| `deckcast/net/local_service.hpp` | `LocalAnnouncer`, `find_local_services`, `LocalService`, `LocalNetwork` and `local_address` |

These functions are not for the audio thread, because they wait for the network. Use them on a worker thread.

## HTTP

`HttpClient` is an interface with two functions, `send()` and `download()`. `make_curl_client()` gives the libcurl client. A test or a product can give its own client, for example a client that reads saved responses.

- `send()` fails with `io` only when no response arrives: a DNS, connection, TLS or timeout failure, or a body larger than `max_body`. A status of 400 or more is a response, not a failure.
- The client follows redirects (5 by default). `final_url` is the URL after the redirects, and `headers` are the headers of the last response.
- libcurl uses the proxy settings of the environment (`http_proxy`, `https_proxy` and `no_proxy`). `use_proxy = false` turns them off, for a server on the local network.
- One libcurl client sends one request at a time. Requests from more than one thread wait for each other. To send requests in parallel, make more than one client.

`download(request, file)` writes the body of a GET request to a file, for bodies that are too large for memory (`max_body` does not apply).

- The data goes to the file name with `.part` added (`part_file()`). When all data is there, the `.part` file becomes the file.
- With `DownloadOptions::resume` (the default), an existing `.part` file continues with a `Range` request. A server that sends the whole file (status 200) replaces the `.part` file. A server that refuses the range (status 416) gets one more request from the start.
- The progress function gets the bytes so far and the total, and returns false to stop. A stop gives `conflict` and keeps the `.part` file for a later resume.
- A status of 404 gives `not_found`, another status of 400 or more gives `io`. Both remove the `.part` file.
- The libcurl client writes each block when it arrives. `request.timeout` is then the longest time with no data, not the time of the whole download.
- The implementation of the interface calls `send()` and writes the body, so a test client needs only `send()`.

`RateLimiter` makes sure that requests start at least an interval apart. `send_with_retry()` sends a request through a limiter. It tries again after a failure of `send()`, or after a status of 429, 502, 503 or 504. The delay starts at `first_delay` and doubles each time, up to `max_delay`. A `Retry-After` header (in seconds) sets the delay, also up to `max_delay`.

## WebSocket client

`connect_websocket()` is a WebSocket client (RFC 6455) for text messages over TCP or TLS. It does the opening handshake, checks `Sec-WebSocket-Accept`, and checks the subprotocol when it asked for one. It masks each frame that it sends. It answers pings, joins messages that come in parts, and gives the close code of the server. It refuses frames over 16 MiB. A connection with no TLS is only for a trusted network.

`TlsOptions` selects how the client tests the server:

| Option | The client accepts |
| --- | --- |
| None | A certificate from a trusted issuer, for the name of the server |
| `ca_bundle` | The same, with the issuers of this file |
| `pinned_key` | Only a server with this key. The fingerprint is the SHA-256 hash of the public key |
| `any_server` | Each server. Only the pairing uses it, because the pairing tests `server_key()` with the code |

TLS needs OpenSSL. `has_tls()` tells if the build has it. Without it, a connection with TLS gives `unsupported`.

`CurlClientOptions::pinned_key` is the same rule for HTTP requests. A libcurl that cannot do it gives `unsupported` for each request.

`WebSocket` is an interface, so that a test can give a client that plays a script. `dc_obs` uses it to control OBS.

## Search on the local network

A program tells the local network that it is there, and a different program finds it with no server and no address. The two sides use multicast DNS (RFC 6762) and DNS-SD (RFC 6763), as printers and media players do. Thus the usual network tools also show the DeckCast programs.

```cpp
const auto announcer = dc::net::LocalAnnouncer::start({"Vox on BAR-PC", "_deckcast._tcp", "deckcast-3f2a", 8650, texts, ""});
for (const auto& service : dc::net::find_local_services("_deckcast._tcp")) {
    connect_to(service.address, service.port);
}
```

- **Announcer.** `LocalAnnouncer` answers on UDP port 5353 on a thread of its own. It shares the port with the service of the operating system. It looks for new network connections of the computer after some seconds. Its end tells the network that the service ended.
- **Search.** `find_local_services()` sends its question from a free port again and again. The programs answer directly to this port. It waits for the complete time, because an answer can come late.
- **Trust.** Each computer on the network can answer with false values. Use a result only as a hint, and test the key of the server when you connect.
- **Names.** The announcer does not test if a different computer uses its name. Make the name and the host name unique, for example with a part of the key.
- **IPv4 only.** The search does not use IPv6.
- **Blocked networks.** Some guest networks do not send multicast messages. The program must then get the address in a different way.

## Release model

Each service fills the same `ReleaseInfo`. A release has one or more media (`MediumInfo`), and each medium has tracks (`TrackInfo`). A track artist is empty when it is the same as the release artist.

`DiscToc` is the table of contents of an audio CD. The offsets are in sectors (1/75 second) and include the lead-in of 150 sectors. Give only the audio tracks of the first session. For an enhanced CD, do not give the data track.

`musicbrainz_disc_id()` calculates the MusicBrainz disc ID: the SHA-1 hash of the TOC in hexadecimal text, in Base64 with `.`, `_` and `-` in place of `+`, `/` and `=`. The tests check two published examples.

`rank_releases()` sorts candidate releases from the best match to the worst. `toc_match()` gives each medium a score from 0 to 1:

| Condition | Score |
| --- | --- |
| The medium has the disc ID of the TOC | 1 |
| Same track count, all track lengths within 2 s | 0.99 |
| Same track count | 0.5, plus up to 0.49 for the track lengths. A difference of 2 s or less gives full credit, 10 s or more gives none, and an unknown length gives half credit |
| Different track count | Up to 0.25, from the ratio of the two counts |

The release gets the score of its best medium. `matched_medium` is the index of that medium.

## MusicBrainz and the Cover Art Archive

`MusicBrainzClient` uses web service version 2 with JSON.

| Function | Request |
| --- | --- |
| `lookup_disc(toc)` | `/discid/<id>?toc=...`. MusicBrainz gives the releases with the disc ID. When no release has it, MusicBrainz gives the releases with a similar TOC. The releases are ranked against the TOC |
| `release(id)` | `/release/<id>` with the artist credits, labels, recordings, release group and ISRCs |
| `search_releases(query)` | `/release?query=...` with the barcode, catalogue number, artist and title. The results have track counts but no tracks |
| `search_recordings(artist, title)` | `/recording?query=...` |
| `front_cover(id, size)` | `https://coverartarchive.org/release/<id>/front-<size>`. Sizes 250, 500 and 1200 give thumbnails; 0 gives the original image |

MusicBrainz permits one request each second from one application, and it refuses requests without a good User-Agent. Set `user_agent` to the product name, its version and a contact URL, for example `DeckCast-Dub/1.0 ( https://example.org )`. Use one `MusicBrainzClient` for each process, so that one limiter controls all requests.

## Discogs

Discogs has no disc ID lookup. `DiscogsClient::match_disc()` searches by barcode, catalogue number or artist and title. Then it gets the first candidates with their tracks and ranks them against the TOC. Each candidate costs one request.

- The database search needs the personal access token of the user (`token`). Without a token, `search()` fails with `unsupported`. Do not write the token to logs.
- With a token, Discogs permits 60 requests a minute, and the client waits 1 s between requests. Without a token, it permits 25 a minute, and the client waits 2.4 s.
- When the header `X-Discogs-Ratelimit-Remaining` is 0, the client waits `exhausted_wait` (60 s) before the next request.
- Discogs adds a number to names that are not unique, for example "Nirvana (2)". `discogs_clean_name()` removes it.
- A position such as `1-3`, `CD2-5` or `2.5` gives the medium number. Other positions, such as `A1` and `B2` on vinyl, stay on the current medium. Headings are skipped. The sub-tracks of an index track become tracks.

Before the commercial release, read the API terms of Discogs again. They limit commercial use of the data.

## LRCLIB

`LrclibClient::get()` gets the lyrics of one track by its artist, title, album and length (`/api/get`). LRCLIB accepts a length difference of 2 s. `search()` searches by free text (`/api/search`).

`parse_lrc()` reads synchronized lyrics in LRC format. It reads the time tags `[mm:ss]`, `[mm:ss.x]`, `[mm:ss.xx]` and `[mm:ss.xxx]`, more than one tag on one line, and the `[offset:ms]` tag. It skips other tags, such as `[ar:...]`. It also reads the word times `<mm:ss.xx>` of the enhanced LRC format into `LyricLine::words`. A word time at the end of a line goes into `LyricLine::end`. The lines are sorted by time.

## AcoustID

`AcoustIdClient` uses web service version 2 with JSON. It sends POST requests with the fields in the body, and the application key and the user key in the headers `Acoustid-App-Key` and `Acoustid-User-Key`.

- `lookup(fingerprint, duration_s)` gives the AcoustID tracks of a fingerprint, best first, with their MusicBrainz recordings and albums.
- `request_link(device)` and `link_status(user_key)` connect the AcoustID account of the user: the user approves a short code at acoustid.org/link.
- A response with the status "error" gives an error code from the code of the service: 6 (wrong user key) and 21 (user key required) give `unsupported`, and `acoustid_needs_user()` is true for them. 4 (wrong application key) gives `internal`, 14 (rate limit) gives `conflict`, 1 to 3 give `invalid_argument` and the others give `io`.
- `program_acoustid_key()` gives the application key of the build, from the environment variable `DECKCAST_ACOUSTID_API_KEY` when CMake configured `dc_net`. `acoustid_app_key(setting)` gives the key of a setting, or the key of the build when the setting is empty.
- `acoustid_website`, `acoustid_link_page`, `acoustid_apps_page` and `acoustid_credit` are the links and the credit line that the program shows.
- The client sends at most one request in each `interval` (334 ms: AcoustID permits about 3 each second).

[specs/removable-drives.md](../specs/removable-drives.md) section 4.3 tells how a program uses the client.

## Errors

The service clients turn the HTTP status into an error code:

| Status | Error code |
| --- | --- |
| 200 to 299 | Success |
| 400 | `invalid_argument` |
| 401, 403 | `unsupported` |
| 404 | `not_found` |
| 429, 503 (after the retries) | `conflict` |
| Other | `io` |

A body that is not JSON gives `parse`.

## Tests

The service tests use `FakeHttpClient` in `libs/net/tests/fake_http.hpp`. It gives prepared responses and records the requests. The test data is invented. The tests do not connect to the services.

The libcurl tests start an HTTP server on 127.0.0.1 in the test process. `CurlDownload.*` checks downloads to a file, a resume of a `.part` file, a server that ignores the range, a missing file and a stop. They are skipped on Windows, because the test server uses POSIX sockets.

- `dns_message_test` checks the DNS messages, names with pointers, and damaged messages.
- `local_service_test` checks the answers with no network. It also runs an announcer and a search on the loopback interface.
- `websocket_frame_test` checks the frames against the examples of RFC 6455, all the length forms, and frames that break the protocol.
- `websocket_test` runs a WebSocket server on 127.0.0.1 in the test. It checks the handshake, pings, messages in parts, the close code, and bad handshakes.

## Benchmarks

`dc_net_bench` measures the disc ID, the reading of an AcoustID lookup with 10 results, the reading of a MusicBrainz release with 40 tracks, the ranking of 25 releases, the reading of 200 lines of LRC, and the answer to a search on the local network.

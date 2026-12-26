# dc_client

`dc_client` is layer 3 of core, in the `connection` kit. It connects a program to a DeckCast server, for example Keep or Backline. It uses `dc_base` and `dc_net`. nlohmann/json is a private dependency. A program that uses only `dc_client` does not get a web server.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/client/server_link.hpp` | `ServerLink`, `LinkSettings`, `LinkState` and `ApiRequest` |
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

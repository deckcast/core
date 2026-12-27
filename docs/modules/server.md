# dc_server

`dc_server` is layer 3 of core, in the `connection` kit. It is the web server of the DeckCast programs: Keep, Backline, and later Floor and Vox. A program gives its routes, its roles and its ways to sign in. `dc_server` checks each request and runs the handler.

It uses `dc_base`, `dc_client`, `dc_db` and `dc_net`. OpenSSL makes the random tokens and the certificates. Drogon moves the bytes, and only `src/drogon_server.cpp` includes it. The build option `DC_WITH_SERVER` is OFF by default. Without it, `make_web_server()` gives `unsupported`, and all the other parts work.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/server/server.hpp` | `HttpServer`, `Api`, `ServerOptions`, `make_web_server` and `has_web_server` |
| `deckcast/server/local_server.hpp` | `LocalServer`: the same rules with no network, for tests |
| `deckcast/server/router.hpp` | `Router`, `Route`, `Access` and `Handler` |
| `deckcast/server/caller.hpp` | `Caller` and `ChannelRole`: who sent a request, with the roles |
| `deckcast/server/http.hpp` | `HttpRequest`, `HttpReply` and `FilePart` |
| `deckcast/server/roles.hpp` | `Roles`: which role has which permission |
| `deckcast/server/sign_in.hpp` | `SignInMethod`, `TokenSignIn` and `connections_of` |
| `deckcast/server/password_sign_in.hpp` | `PasswordSignIn` and `TryLimit`: the sign-in of people |
| `deckcast/server/accounts.hpp` | `AccountStore`, `SessionStore` and `PasswordHash` |
| `deckcast/server/tokens.hpp` | `TokenStore`, `TokenInfo` and `install_server_schema` |
| `deckcast/server/live.hpp` | `LiveRoute`, `LiveConnection`, `LiveHub` and `CloseCode`: messages in the two directions |
| `deckcast/server/pairing.hpp` | `PairingDesk`: the program side of the pairing with a screen |
| `deckcast/server/screen_desk.hpp` | `ScreenDesk` and `ScreenInfo`: finds, pairs and controls the screens of a program |
| `deckcast/server/certificate.hpp` | `use_own_certificate`, `check_certificate` and `key_fingerprint` |
| `deckcast/server/settings.hpp` | `ServerSettings`, `check_settings` and `is_loopback` |

## Example

```cpp
dc::server::Api api;
api.roles.add("reader", {"read"}).add("editor", {"edit"}, {"reader"});
api.sign_in.push_back(std::make_unique<TokenSignIn>(TokenStore("keep"), connections_of(*pool)));
api.router.add({"GET", "/api/v1/assets/{id}", "read", [&](const Caller& caller, const HttpRequest& request) {
    const auto id = request.id("id");
    return id ? show_asset(caller, id.value()) : HttpReply::error(id.error());
}});
auto server = dc::server::make_web_server(std::move(api), options);
if (server.ok() && server.value()->start().ok()) {
    while (server.value()->wait_for(std::chrono::minutes(1))) {
        do_the_regular_work();
    }
}
```

## Steps of a request

| Step | Thread | Reply when it fails |
| --- | --- | --- |
| The server is on | Network | 503 |
| The path has a route | Network | 404 |
| The path has the method | Network | 405 with `Allow` (204 for `OPTIONS`) |
| The body is not larger than the limit | Network | 413 |
| Fewer than `max_waiting` requests wait | Network | 503 with `Retry-After` |
| The caller signed in | Worker | 401 with `WWW-Authenticate` |
| The role has the permission of the route | Worker | 403 |
| The handler makes the reply | Worker | 500 for an exception, with no details |

A handler runs on a worker thread, so it can wait for the database. More than one thread can call it at the same time.

## Routes

A pattern has parts with text and parts with a name, for example `/api/v1/files/{id}/content`. Text has priority over a name. The search compares each part of the path as it arrived and then removes its % codes. Thus `%2F` in a name does not make a new part, and `..` is a usual text that no route has. A GET route also answers HEAD.

The routes are in a tree. The time of a search depends on the number of parts in the path, not on the number of routes.

`Access::open` is for a route with no sign-in, for example `/api/v1/status`. `max_body` gives one route a different limit, for example for uploads. `headers` go into each reply of the route, also into a 401, 403 or 413.

`Access::any_role` is for a route that each signed-in person can use, also a person with no role.

## Roles and channels

A role is a set of permissions. The program names both. A caller has a role on all the channels, roles on single channels, or both.

`Route::channel` names the part of the path with the ID of the channel. The caller then needs the permission on this channel.

```cpp
Route edit{"PUT", "/api/v1/channels/{channel}/title", "edit", change_title};
edit.channel = "channel";
```

- A route with no `channel` needs a role on all the channels. Thus a forgotten `channel` refuses too much, and never permits too much.
- When the channel is in the body, the handler calls `Roles::permits(caller, permission, channel)`.
- `LiveRoute::channel` does the same with a value of the query, for example `/api/v1/live?channel=3`. `LiveHub` can select the connections of a channel.
- The role of a token is for all the channels.

## Live messages

A `LiveRoute` in `Api::live` is a path for WebSocket connections. The sign-in, the roles and the worker threads are the same as for a request.

```cpp
dc::server::LiveHub screens;
api.live.push_back({"/api/v1/live", "show", [&](const LivePtr& c) { screens.add(c); }, use_message,
                    [&](const LivePtr& c) { screens.remove(c); }});
screens.send(layout);
```

- **Order.** The events of one connection run one after the other, in the order of the messages. The events of two connections can run at the same time.
- **Sending.** `send()` does not wait for the network. Each thread can call it.
- **Clock.** The server answers the clock messages of `dc_client` by itself. The handlers do not see them.
- **Lost connections.** The server sends a ping each 10 s and closes a connection that is silent for 30 s.
- **Limits.** A message has 256 KiB at most. A caller that sends faster than the server works gets the close code 1008.

| Close code | Meaning |
| --- | --- |
| 1000 | The work is done, or the path has no live route |
| 1001 | The server is off |
| 1008 | The caller sends too fast |
| 4401 | The sign-in is wrong, or the token was revoked |
| 4403 | The role does not permit the route |
| 4503 | The server has too much work |

One message to 100 screens arrives at the last screen after about 3.5 ms (`BM_LiveToAll`, server and screens on one computer with 4 CPUs).

## Pairing

`PairingDesk` keeps the screens that wait, 32 at most. `pair(code, name)` finds the screen that shows the code, calls the function that makes its token, and sends the answer. It is slow by design, so call it on a worker thread. [dc_client](client.md#pairing) describes the messages and the proofs.

The names of the waiting screens come from computers that did not sign in. Show them only as text.

## Screens

`ScreenDesk` is all that a program needs for its screens. It joins the announcement on the local network, the pairing, the tokens, the live route and the files. [dc_client](client.md#screens) describes the messages.

```cpp
dc::server::ScreenDesk screens({"Vox on BAR-PC", "vox", key}, connections_of(*pool));
screens.add_to(api);
// Start the server here.
screens.announce(server.port());
screens.pair("K7QM-3XPD", "Bar");
screens.show_all({0, dc::client::karaoke_zones(settings, video, lyrics)});
screens.set_song({0.0, dc::server::live_time_ns(), 1.0});
```

| Route | Function |
| --- | --- |
| `/api/v1/pair` | The screens that show a code |
| `/api/v1/screens/live` | The layouts, the song and the states |
| `GET /api/v1/screens/files/{id}` | The files that the program shares, with ranges |

- **Newest picture.** The desk keeps the newest layout of each screen and the song. A screen that comes back shows them at once. The database keeps only the list of the screens, so a program sends its layouts again when it starts.
- **Speed.** A layout for 100 screens needs 0.004 ms on the thread of the program (`BM_ScreenDesk`).
- **Same name.** A new screen with the name of an old one takes its place and its layout. The old one is removed.
- **Tokens.** The screens have a token service of their own, `<product>-screen`. Their role permits only the two routes above.
- **Files.** Only a file that the program shares goes out. Its ID comes from its path, its size and its time. A file that changed gives 404 until the program shares it again.

The example program `dc_screen_desk` controls screens from the command line. Use it to test a screen before Floor and Vox have their own pages:

1. Build core with `DC_WITH_SERVER=ON`.
2. Start `dc_screen_desk --folder my-desk` on a computer in the network of the screen.
3. Type `pair <code> Bar` with the code that the screen shows.
4. Type `video <file>`, `lyrics <file>` and `play`. Type `help` for all the commands.

## Certificate

`use_own_certificate()` makes a certificate and a key at the first start, and uses the same files later. A browser does not trust this certificate, but a paired screen does, because it remembers the key. A damaged file gives an error. The function does not make a new key then, because all the screens would need a new pairing.

## Sign-in

The server asks the `SignInMethod` objects in their order. A method gives:

- A `Caller`: the request continues.
- No value: the request does not use this method, and the server asks the next one.
- `not_found`: the caller is refused with 401.
- A different error: a failure of the server. The caller gets 500, or 503 when the database is busy, with no details.

## Accounts

A person has one account for all the programs of a shared database. Each program (service) has its own roles for the account. A program that runs alone needs no account.

`AccountStore` adds and changes the accounts. `PasswordSignIn` is the sign-in method, and it has these routes:

| Route | Function |
| --- | --- |
| `POST /api/v1/session` | Tests `login` and `password`, and gives the text of a session |
| `GET /api/v1/session` | Gives the name and the roles of the caller |
| `DELETE /api/v1/session` | Signs out |
| `POST /api/v1/session/password` | Changes the password. It needs the old one |

- **Password.** The database has only a hash (scrypt with a random salt, 32 MiB, about 0.1 s). A password has 10 characters at least.
- **Session.** The caller sends the session in `Authorization: Bearer`, the same as a token. A session ends after 14 days with no use. A new password, or an account that is turned off, ends all the sessions of the account in all the programs.
- **Wrong passwords.** After 5 wrong tries for a login from one address, each new try must wait: 1 s, 2 s, 4 s and so on, up to 5 minutes. The reply is 429 with `Retry-After`. An unknown login gives the same reply, after the same time, as a wrong password.
- **Proxy.** Behind a proxy, all the callers have the address of the proxy. The limit is then for each login.
- **Load.** At most 4 password tests run at the same time. Other callers get 503.
- **Log.** The program gives a function that gets each try, with the login, the address and the result.
- **Changed roles.** A new role is active with the next request. A live connection keeps its old role, so close it with `LiveHub::close()`.

`TokenSignIn` refuses only a text that starts with the name of its service. Other texts go to the next method, so one server can have more than one token service.

## Tokens

A token is the name of the service, `_` and 64 hexadecimal digits, for example `keep_3f...`. The table `server_token` keeps its SHA-256 hash, its role and what it belongs to. The text of a token is available only when `create()` makes it. A token of one service does not work for a different service in the same database. The time of the last use changes at most once a minute.

## Web server

- **One for each process.** Drogon can run only one time in a process. A second `start()` of a different server gives `conflict`. `stop()` and `start()` of the same server work again and again: a server that is off refuses new connections and requests. The port closes when the server object is destroyed.
- **Port.** `start()` tests the port first, because Drogon ends the program when it cannot open it. Port 0 selects a free port. `port()` gives it.
- **Address.** `listen` is an IP address or `localhost`. A different name gives an error, because Drogon would listen on all the addresses.
- **TLS.** `tls.cert` and `tls.key` are PEM files. `make_web_server()` tests that they belong together. A Drogon with no TLS gives `unsupported`, because it would send the tokens as plain text.
- **Plain HTTP.** `check_settings()` refuses it on an address that other computers can reach, unless `allow_plain_http` is on.
- **File server.** Drogon can send the files of the working folder. `dc_server` answers all requests before Drogon looks for a file, so this function never runs.
- **Large bodies.** A body over 1 MiB goes to a file in a temporary folder that only the user of the program can read. The folder goes away with the server.
- **Signals.** `end_on_signals` is for a program with no window: SIGINT and SIGTERM make `wait_for()` give false. A program with a window keeps its own signal handling.

### A second port with plain HTTP

A phone shows a warning for a certificate that a program makes for itself. A page that each person on the local network can open needs a port with no certificate. `ServerOptions::plain` opens it:

```cpp
options.plain = {.path = "/tonight", .port = 8660};
```

- The port gives only the routes with `Access::open` below the path. Each other request gets the status 404, also with a correct token.
- It has no live connections.
- When a different program uses the port, the system selects one. `plain_port()` gives the number.
- Texts cross the network with no encryption. Do not use it for a page with a sign-in.

## Settings

`ServerSettings::bind()` connects the settings to a `SettingsMap`, so that a program can add its own keys.

| Key | Default | Meaning |
| --- | --- | --- |
| `listen` | `127.0.0.1` | The address to listen on |
| `port` | Set by the program | The TCP port |
| `tls.cert`, `tls.key` | None | The certificate and its private key |
| `allow_plain_http` | `false` | Permits plain HTTP on each address, for a server behind a TLS proxy |
| `io_threads` | `0` | The network threads. 0 gives one for each CPU |
| `workers` | `8` | The threads that run the handlers |
| `max_waiting` | `1024` | The most requests that wait for a worker |
| `max_body_bytes` | 1 MiB | The largest body of a route with no limit of its own |

## Tests

`LocalServer` answers requests in the same program. Use it to test the handlers, the roles and the sign-in of a program with no port. The tests of the web server open a port on 127.0.0.1. ctest starts a process for each test, because one process can have only one web server.

# dc_obs

`dc_obs` is layer 3 of core. It controls OBS Studio over the network, through the WebSocket server that OBS 28 and later contain (obs-websocket, protocol 5, RPC version 1). It uses `dc_base`. nlohmann/json reads and writes the messages. It is a private dependency. `dc_obs` contains no OBS code and loads no OBS library, so it has no licence conditions from OBS.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/obs/client.hpp` | `ObsClient`, `ObsOptions`, `ObsVersion`, `SceneList`, `OutputStatus`, `ObsEvent`, the `events` groups and `obs_authentication` |
| `deckcast/obs/websocket.hpp` | `WebSocket`, `WebSocketOptions` and `connect_websocket` |

The functions wait for the network. Do not call them from the audio thread or the UI thread. Use one `ObsClient` from one thread at a time.

## Set up OBS

1. In OBS, open **Tools > WebSocket Server Settings**.
2. Turn on **Enable WebSocket server**. The default port is 4455.
3. Keep **Enable Authentication** on, and copy the password into `ObsOptions::password`.

## Connect

`ObsClient::connect()` opens the WebSocket connection with the subprotocol `obswebsocket.json`. Then it reads the hello message of OBS, sends the identify message, and waits for the identified message. When OBS asks for a password, the identify message has the authentication string:

```
Base64(SHA-256(Base64(SHA-256(password + salt)) + challenge))
```

`obs_authentication()` calculates it. The tests check the example of the obs-websocket protocol documentation.

| Error | Cause |
| --- | --- |
| `not_found` | The host name is not known. |
| `io` | No connection, a timeout, or OBS closed the connection. A wrong password gives the message "OBS refused the password." |
| `invalid_argument` | OBS asks for a password, and `ObsOptions::password` is empty. |
| `parse` | The server is not an obs-websocket server. |

`ObsOptions::events` selects the groups of events that OBS sends. The default is `general`, `scenes` and `outputs`.

## Requests

| Function | obs-websocket request |
| --- | --- |
| `version()` | `GetVersion` |
| `scenes()` | `GetSceneList`. The names come from the top of the scene list of OBS to the bottom. |
| `set_program_scene()` | `SetCurrentProgramScene` |
| `set_preview_scene()` | `SetCurrentPreviewScene`. Studio mode must be on. |
| `transition()` | `TriggerStudioModeTransition` |
| `start_stream()`, `stop_stream()`, `stream_status()` | `StartStream`, `StopStream`, `GetStreamStatus` |
| `start_record()`, `stop_record()`, `pause_record()`, `resume_record()`, `record_status()` | `StartRecord`, `StopRecord` (gives the file path), `PauseRecord`, `ResumeRecord`, `GetRecordStatus` |
| `set_input_mute()` | `SetInputMute` |
| `set_text()` | `SetInputSettings` with `text`. Use it to show the track that plays now in a text source. |

`call()` sends any other request. Give the request data as a JSON object in text. It gives the response data as JSON text. When OBS refuses a request, `call()` gives `conflict` with the code and the comment of OBS.

## Events

`poll()` waits for the first event, then also takes the events that already arrived. It gives the events in the order of arrival. Events that arrive while a request waits for its response are kept, and the next `poll()` gives them first.

Each `ObsEvent` has the event type and the event data as JSON text. For the common events, it also has the fields:

| Event | Fields |
| --- | --- |
| `CurrentProgramSceneChanged`, `CurrentPreviewSceneChanged` | `scene` |
| `StreamStateChanged`, `RecordStateChanged` | `active` and `state`, for example `OBS_WEBSOCKET_OUTPUT_STARTED` |

## WebSocket client

`connect_websocket()` is a WebSocket client (RFC 6455) for text messages over TCP. It does the opening handshake, checks `Sec-WebSocket-Accept`, and checks the subprotocol when it asked for one. It masks each frame that it sends. It answers pings, joins messages that come in parts, and gives the close code of the server. It refuses frames over 16 MiB. It does not support TLS (`wss://`), because the WebSocket server of OBS does not use TLS. To control OBS on another computer, use a trusted network or a tunnel.

## Media

`dc_obs` controls OBS. It does not move audio or video. To send the program of DeckCast to OBS, use `dc_ndi` and the DistroAV plugin of OBS. See [ndi.md](ndi.md).

## Tests

- `frame_test` checks the frames against the examples of RFC 6455, all the length forms, and frames that break the protocol.
- `websocket_test` runs a WebSocket server on 127.0.0.1 in the test. It checks the handshake, pings, messages in parts, the close code, and bad handshakes.
- `client_test` plays obs-websocket messages through a fake connection. It checks identify, authentication, requests, refused requests, the scene order, the output status and events.

The tests do not need OBS.

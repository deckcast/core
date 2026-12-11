// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A client of the OBS Studio WebSocket server (obs-websocket protocol 5, RPC version 1).
/// It controls OBS over the network: scenes, stream, record, inputs and text sources.

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/obs/websocket.hpp>

namespace dc::obs {

/// The groups of events that the client asks for. Combine them with |.
namespace events {
inline constexpr std::uint32_t general = 1U << 0;       ///< General events, for example ExitStarted.
inline constexpr std::uint32_t config = 1U << 1;        ///< Scene collections and profiles.
inline constexpr std::uint32_t scenes = 1U << 2;        ///< Scenes, and the program and preview scene.
inline constexpr std::uint32_t inputs = 1U << 3;        ///< Inputs, for example mute and volume.
inline constexpr std::uint32_t transitions = 1U << 4;   ///< Transitions.
inline constexpr std::uint32_t filters = 1U << 5;       ///< Filters.
inline constexpr std::uint32_t outputs = 1U << 6;       ///< Stream, record and replay buffer.
inline constexpr std::uint32_t scene_items = 1U << 7;   ///< Scene items.
inline constexpr std::uint32_t media_inputs = 1U << 8;  ///< Media inputs.
inline constexpr std::uint32_t vendors = 1U << 9;       ///< Events of plugins.
inline constexpr std::uint32_t ui = 1U << 10;           ///< The user interface, for example studio mode.
inline constexpr std::uint32_t all = (1U << 11) - 1U;   ///< All the groups above.
}  // namespace events

/// The settings of a connection to OBS.
struct ObsOptions {
    std::string host{"127.0.0.1"};   ///< The computer that runs OBS.
    std::uint16_t port{4455};        ///< The port of the WebSocket server of OBS.
    std::string password;            ///< The password. Empty when OBS asks for none.
    std::uint32_t timeout_ms{3000};  ///< The time for the connection and for each request.
    std::uint32_t events{events::general | events::scenes | events::outputs};  ///< The events to get.
};

/// The versions of OBS and of its WebSocket server.
struct ObsVersion {
    std::string obs;        ///< The OBS Studio version, for example "31.0.0".
    std::string websocket;  ///< The obs-websocket version, for example "5.5.0".
    int rpc{0};             ///< The RPC version.
    std::string platform;   ///< The platform, for example "windows".
};

/// The scenes of OBS.
struct SceneList {
    std::string program;              ///< The scene on program.
    std::string preview;              ///< The scene on preview. Empty when studio mode is off.
    std::vector<std::string> scenes;  ///< The names, in the order of the scene list of OBS, from the top.
};

/// The state of the stream or the recording.
struct OutputStatus {
    bool active{false};           ///< The output runs.
    bool paused{false};           ///< The recording is paused.
    bool reconnecting{false};     ///< The stream connects again after a failure.
    std::string timecode;         ///< The time since the start, for example "00:12:03.250".
    std::int64_t duration_ms{0};  ///< The time since the start in milliseconds.
    std::int64_t bytes{0};        ///< The bytes that the output wrote.
};

/// One event of OBS.
struct ObsEvent {
    std::string type;            ///< The event type, for example "CurrentProgramSceneChanged".
    std::string data;            ///< The event data as JSON text.
    std::string scene;           ///< The scene name of a scene event.
    std::optional<bool> active;  ///< outputActive of an output event.
    std::string state;           ///< outputState of an output event, for example "OBS_WEBSOCKET_OUTPUT_STARTED".
};

/// A connection to OBS. Use it from one thread at a time.
class ObsClient {
public:
    /// Connects to OBS and identifies. Gives io with the reason when OBS refuses the password.
    [[nodiscard]] static Result<ObsClient> connect(const ObsOptions& options);

    /// Identifies on a connection that is open. The tests use it with a fake connection.
    [[nodiscard]] static Result<ObsClient> start(std::unique_ptr<WebSocket> socket, const ObsOptions& options);

    /// Sends one request and waits for its response. data is a JSON object as text.
    /// Gives the response data as JSON text ("{}" when there is none). Gives conflict with the
    /// comment of OBS when OBS refuses the request.
    [[nodiscard]] Result<std::string> call(std::string_view request, std::string_view data = "{}");

    /// Gives the versions.
    [[nodiscard]] Result<ObsVersion> version();
    /// Gives the scenes.
    [[nodiscard]] Result<SceneList> scenes();
    /// Puts a scene on program.
    [[nodiscard]] Result<void> set_program_scene(std::string_view scene);
    /// Puts a scene on preview. Studio mode must be on.
    [[nodiscard]] Result<void> set_preview_scene(std::string_view scene);
    /// Starts the transition from preview to program in studio mode.
    [[nodiscard]] Result<void> transition();
    /// Starts the stream.
    [[nodiscard]] Result<void> start_stream();
    /// Stops the stream.
    [[nodiscard]] Result<void> stop_stream();
    /// Gives the state of the stream.
    [[nodiscard]] Result<OutputStatus> stream_status();
    /// Starts the recording.
    [[nodiscard]] Result<void> start_record();
    /// Stops the recording. Gives the path of the file.
    [[nodiscard]] Result<std::string> stop_record();
    /// Pauses the recording.
    [[nodiscard]] Result<void> pause_record();
    /// Continues the recording after a pause.
    [[nodiscard]] Result<void> resume_record();
    /// Gives the state of the recording.
    [[nodiscard]] Result<OutputStatus> record_status();
    /// Mutes or unmutes an input.
    [[nodiscard]] Result<void> set_input_mute(std::string_view input, bool muted);
    /// Sets the text of a text source, for example to show the track that plays now.
    [[nodiscard]] Result<void> set_text(std::string_view input, std::string_view text);

    /// Waits up to timeout_ms for events. Gives the events that arrived, maybe none.
    [[nodiscard]] Result<std::vector<ObsEvent>> poll(std::uint32_t timeout_ms);

    /// Gives the obs-websocket version from the hello message.
    [[nodiscard]] const std::string& server_version() const noexcept { return server_version_; }

private:
    /// Takes the identified connection.
    ObsClient(std::unique_ptr<WebSocket> socket, std::uint32_t timeout_ms, std::string server_version);

    /// Handles one message that is not the response that call() waits for.
    void keep_event(const std::string& message);

    std::unique_ptr<WebSocket> socket_;
    std::uint32_t timeout_ms_;
    std::string server_version_;
    std::deque<ObsEvent> pending_;
    std::uint64_t next_id_{1};
};

/// Gives the authentication string of obs-websocket:
/// Base64(SHA-256(Base64(SHA-256(password + salt)) + challenge)).
[[nodiscard]] std::string obs_authentication(std::string_view password, std::string_view salt,
                                             std::string_view challenge);

}  // namespace dc::obs

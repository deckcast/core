// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
#include <chrono>
#include <deckcast/base/crypto.hpp>
#include <deckcast/obs/client.hpp>
#include <iterator>
#include <nlohmann/json.hpp>
#include <utility>

namespace dc::obs {

namespace {

using nlohmann::json;

/// The opcodes of obs-websocket.
enum Op : int {
    op_hello = 0,
    op_identify = 1,
    op_identified = 2,
    op_event = 5,
    op_request = 6,
    op_response = 7,
};

/// The RPC version that the client speaks.
constexpr int rpc_version = 1;

/// Reads a message as JSON. Gives a discarded value when the text is not JSON.
json parse(const std::string& text) {
    return json::parse(text, nullptr, false);
}

/// Gives a text field of an object, or an empty text.
std::string text_of(const json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// Gives a number field of an object, or 0.
std::int64_t number_of(const json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_number() ? it->get<std::int64_t>() : 0;
}

/// Gives a true or false field of an object, or false.
bool bool_of(const json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_boolean() && it->get<bool>();
}

/// Waits for one message until the deadline. Gives a parse error for a message that is not a JSON
/// object with "op" and "d", and an io error after the deadline.
Result<json> receive_message(WebSocket& socket, std::chrono::steady_clock::time_point deadline) {
    while (true) {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return Error{ErrorCode::io, "OBS did not answer before the timeout."};
        }
        auto message = socket.receive(static_cast<std::uint32_t>(left.count()));
        if (!message) {
            std::string text = message.error().message;
            switch (socket.close_code()) {
                case 4009: text = "OBS refused the password."; break;
                case 4010: text = "OBS does not support RPC version 1. Update obs-websocket."; break;
                default: break;
            }
            return Error{message.error().code, text};
        }
        if (!message.value()) {
            continue;
        }
        json value = parse(*message.value());
        if (!value.is_object() || !value.contains("op") || !value["op"].is_number_integer() || !value.contains("d") ||
            !value["d"].is_object()) {
            return Error{ErrorCode::parse, "OBS sent a message that is not in the obs-websocket format."};
        }
        return value;
    }
}

/// Makes an event from the data of an event message.
ObsEvent make_event(const json& d) {
    ObsEvent event;
    event.type = text_of(d, "eventType");
    const auto data = d.find("eventData");
    if (data != d.end() && data->is_object()) {
        event.data = data->dump();
        event.scene = text_of(*data, "sceneName");
        if (const auto active = data->find("outputActive"); active != data->end() && active->is_boolean()) {
            event.active = active->get<bool>();
        }
        event.state = text_of(*data, "outputState");
    } else {
        event.data = "{}";
    }
    return event;
}

/// Reads an output status.
OutputStatus make_status(const json& d) {
    OutputStatus status;
    status.active = bool_of(d, "outputActive");
    status.paused = bool_of(d, "outputPaused");
    status.reconnecting = bool_of(d, "outputReconnecting");
    status.timecode = text_of(d, "outputTimecode");
    status.duration_ms = number_of(d, "outputDuration");
    status.bytes = number_of(d, "outputBytes");
    return status;
}

/// Reads the response data of a call as a JSON object.
Result<json> as_object(Result<std::string> response) {
    if (!response) {
        return response.error();
    }
    json value = parse(response.value());
    if (!value.is_object()) {
        return Error{ErrorCode::parse, "OBS sent response data that is not an object."};
    }
    return value;
}

/// Gives the Result of a call without its data.
Result<void> no_data(const Result<std::string>& response) {
    if (!response) {
        return response.error();
    }
    return {};
}

}  // namespace

/// Gives the authentication string.
std::string obs_authentication(std::string_view password, std::string_view salt, std::string_view challenge) {
    std::string first(password);
    first += salt;
    std::string second = to_base64(sha256(first));
    second += challenge;
    return to_base64(sha256(second));
}

/// Connects and identifies.
Result<ObsClient> ObsClient::connect(const ObsOptions& options) {
    WebSocketOptions socket_options;
    socket_options.host = options.host;
    socket_options.port = options.port;
    socket_options.protocol = "obswebsocket.json";
    socket_options.timeout_ms = options.timeout_ms;
    auto socket = connect_websocket(socket_options);
    if (!socket) {
        return socket.error();
    }
    return start(std::move(socket).value(), options);
}

/// Identifies on a connection.
Result<ObsClient> ObsClient::start(std::unique_ptr<WebSocket> socket, const ObsOptions& options) {
    if (!socket) {
        return Error{ErrorCode::invalid_argument, "The connection to OBS is missing."};
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeout_ms);
    auto hello = receive_message(*socket, deadline);
    if (!hello) {
        return hello.error();
    }
    if (hello.value()["op"].get<int>() != op_hello) {
        return Error{ErrorCode::parse, "OBS did not start with a hello message."};
    }
    const json& d = hello.value()["d"];
    json identify = {{"op", op_identify}, {"d", {{"rpcVersion", rpc_version}, {"eventSubscriptions", options.events}}}};
    if (const auto auth = d.find("authentication"); auth != d.end() && auth->is_object()) {
        if (options.password.empty()) {
            return Error{ErrorCode::invalid_argument,
                         "OBS asks for a password. Give the password of the WebSocket server."};
        }
        identify["d"]["authentication"] =
            obs_authentication(options.password, text_of(*auth, "salt"), text_of(*auth, "challenge"));
    }
    if (auto sent = socket->send_text(identify.dump()); !sent) {
        return sent.error();
    }
    ObsClient client(std::move(socket), options.timeout_ms, text_of(d, "obsWebSocketVersion"));
    while (true) {
        auto message = receive_message(*client.socket_, deadline);
        if (!message) {
            return message.error();
        }
        const int op = message.value()["op"].get<int>();
        if (op == op_identified) {
            return client;
        }
        if (op == op_event) {
            client.pending_.push_back(make_event(message.value()["d"]));
        }
    }
}

/// Takes the identified connection.
ObsClient::ObsClient(std::unique_ptr<WebSocket> socket, std::uint32_t timeout_ms, std::string server_version)
    : socket_(std::move(socket)), timeout_ms_(timeout_ms), server_version_(std::move(server_version)) {}

/// Keeps an event that arrived while a call waited.
void ObsClient::keep_event(const std::string& message) {
    const json value = parse(message);
    if (value.is_object() && value.value("op", -1) == op_event && value.contains("d") && value["d"].is_object()) {
        pending_.push_back(make_event(value["d"]));
    }
}

/// Sends one request and waits for its response.
Result<std::string> ObsClient::call(std::string_view request, std::string_view data) {
    json request_data = json::parse(data, nullptr, false);
    if (!request_data.is_object()) {
        return Error{ErrorCode::invalid_argument, "The data of an OBS request must be a JSON object."};
    }
    const std::string id = std::to_string(next_id_++);
    const json message = {
        {"op", op_request},
        {"d", {{"requestType", std::string(request)}, {"requestId", id}, {"requestData", request_data}}}};
    if (auto sent = socket_->send_text(message.dump()); !sent) {
        return sent.error();
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
    while (true) {
        auto reply = receive_message(*socket_, deadline);
        if (!reply) {
            return reply.error();
        }
        const json& d = reply.value()["d"];
        const int op = reply.value()["op"].get<int>();
        if (op == op_event) {
            pending_.push_back(make_event(d));
            continue;
        }
        if (op != op_response || text_of(d, "requestId") != id) {
            continue;
        }
        const auto status = d.find("requestStatus");
        if (status == d.end() || !status->is_object()) {
            return Error{ErrorCode::parse, "OBS sent a response without a status."};
        }
        if (!bool_of(*status, "result")) {
            std::string text =
                "OBS refused " + std::string(request) + " (code " + std::to_string(number_of(*status, "code")) + ")";
            const std::string comment = text_of(*status, "comment");
            if (!comment.empty()) {
                text += ": " + comment;
            }
            return Error{ErrorCode::conflict, text + "."};
        }
        const auto response = d.find("responseData");
        return response != d.end() && response->is_object() ? response->dump() : std::string("{}");
    }
}

/// Gives the versions.
Result<ObsVersion> ObsClient::version() {
    auto d = as_object(call("GetVersion"));
    if (!d) {
        return d.error();
    }
    ObsVersion out;
    out.obs = text_of(d.value(), "obsVersion");
    out.websocket = text_of(d.value(), "obsWebSocketVersion");
    out.rpc = static_cast<int>(number_of(d.value(), "rpcVersion"));
    out.platform = text_of(d.value(), "platform");
    return out;
}

/// Gives the scenes.
Result<SceneList> ObsClient::scenes() {
    auto d = as_object(call("GetSceneList"));
    if (!d) {
        return d.error();
    }
    SceneList out;
    out.program = text_of(d.value(), "currentProgramSceneName");
    out.preview = text_of(d.value(), "currentPreviewSceneName");
    struct Entry {
        std::int64_t index;
        std::string name;
    };
    std::vector<Entry> entries;
    if (const auto list = d.value().find("scenes"); list != d.value().end() && list->is_array()) {
        for (const json& scene : *list) {
            if (scene.is_object()) {
                entries.push_back(Entry{number_of(scene, "sceneIndex"), text_of(scene, "sceneName")});
            }
        }
    }
    // OBS gives index 0 to the scene at the bottom of its list.
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.index > b.index; });
    for (Entry& entry : entries) {
        out.scenes.push_back(std::move(entry.name));
    }
    return out;
}

/// Puts a scene on program.
Result<void> ObsClient::set_program_scene(std::string_view scene) {
    return no_data(call("SetCurrentProgramScene", json{{"sceneName", std::string(scene)}}.dump()));
}

/// Puts a scene on preview.
Result<void> ObsClient::set_preview_scene(std::string_view scene) {
    return no_data(call("SetCurrentPreviewScene", json{{"sceneName", std::string(scene)}}.dump()));
}

/// Starts the studio mode transition.
Result<void> ObsClient::transition() {
    return no_data(call("TriggerStudioModeTransition"));
}

/// Starts the stream.
Result<void> ObsClient::start_stream() {
    return no_data(call("StartStream"));
}

/// Stops the stream.
Result<void> ObsClient::stop_stream() {
    return no_data(call("StopStream"));
}

/// Gives the state of the stream.
Result<OutputStatus> ObsClient::stream_status() {
    auto d = as_object(call("GetStreamStatus"));
    if (!d) {
        return d.error();
    }
    return make_status(d.value());
}

/// Starts the recording.
Result<void> ObsClient::start_record() {
    return no_data(call("StartRecord"));
}

/// Stops the recording.
Result<std::string> ObsClient::stop_record() {
    auto d = as_object(call("StopRecord"));
    if (!d) {
        return d.error();
    }
    return text_of(d.value(), "outputPath");
}

/// Pauses the recording.
Result<void> ObsClient::pause_record() {
    return no_data(call("PauseRecord"));
}

/// Continues the recording.
Result<void> ObsClient::resume_record() {
    return no_data(call("ResumeRecord"));
}

/// Gives the state of the recording.
Result<OutputStatus> ObsClient::record_status() {
    auto d = as_object(call("GetRecordStatus"));
    if (!d) {
        return d.error();
    }
    return make_status(d.value());
}

/// Mutes or unmutes an input.
Result<void> ObsClient::set_input_mute(std::string_view input, bool muted) {
    return no_data(call("SetInputMute", json{{"inputName", std::string(input)}, {"inputMuted", muted}}.dump()));
}

/// Sets the text of a text source.
Result<void> ObsClient::set_text(std::string_view input, std::string_view text) {
    const json data = {
        {"inputName", std::string(input)}, {"inputSettings", {{"text", std::string(text)}}}, {"overlay", true}};
    return no_data(call("SetInputSettings", data.dump()));
}

/// Waits for events.
Result<std::vector<ObsEvent>> ObsClient::poll(std::uint32_t timeout_ms) {
    std::vector<ObsEvent> out(std::make_move_iterator(pending_.begin()), std::make_move_iterator(pending_.end()));
    pending_.clear();
    // Wait for the first event only. After it, take only the events that are already here.
    std::uint32_t wait = out.empty() ? timeout_ms : 0;
    while (true) {
        auto message = socket_->receive(wait);
        if (!message) {
            return message.error();
        }
        if (!message.value()) {
            return out;
        }
        keep_event(*message.value());
        for (ObsEvent& event : pending_) {
            out.push_back(std::move(event));
        }
        pending_.clear();
        wait = 0;
    }
}

}  // namespace dc::obs

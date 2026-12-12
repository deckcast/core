// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/obs/client.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using dc::u16;
using dc::u32;
using dc::usize;

namespace {

using namespace dc::obs;
using nlohmann::json;

/// What the fake server saw and does.
struct Script {
    std::deque<std::string> incoming;                   ///< The messages that receive gives, in order.
    std::vector<json> sent;                             ///< The messages that the client sent.
    std::function<void(const json&, Script&)> respond;  ///< Called for each request that the client sends.
    u16 close_code{0};                                  ///< The close code that receive gives at the end.
    bool closed{false};                                 ///< The client closed the connection.
};

/// A WebSocket that plays a script.
class FakeSocket final : public WebSocket {
public:
    /// Takes the script, which must outlive the socket.
    explicit FakeSocket(Script& script) : script_(script) {}

    /// Keeps the message and lets the script answer.
    dc::Result<void> send_text(std::string_view text) override {
        const json message = json::parse(text);
        script_.sent.push_back(message);
        if (script_.respond && message["op"] == 6) {
            script_.respond(message, script_);
        }
        return {};
    }

    /// Gives the next message, or a close after the last message when a close code is set.
    dc::Result<std::optional<std::string>> receive(u32) override {
        if (!script_.incoming.empty()) {
            std::string text = std::move(script_.incoming.front());
            script_.incoming.pop_front();
            return std::optional<std::string>{std::move(text)};
        }
        if (script_.close_code != 0) {
            code_ = script_.close_code;
            return dc::Error{dc::ErrorCode::io, "closed"};
        }
        return std::optional<std::string>{};
    }

    /// Marks the script as closed.
    void close(u16) override { script_.closed = true; }

    /// Gives the close code.
    u16 close_code() const noexcept override { return code_; }

private:
    Script& script_;
    u16 code_{0};
};

/// Gives a hello message, with authentication when salt is not empty.
std::string hello(const std::string& salt = "", const std::string& challenge = "") {
    json d = {{"obsWebSocketVersion", "5.5.0"}, {"rpcVersion", 1}};
    if (!salt.empty()) {
        d["authentication"] = {{"salt", salt}, {"challenge", challenge}};
    }
    return json{{"op", 0}, {"d", d}}.dump();
}

/// Gives the identified message.
std::string identified() {
    return json{{"op", 2}, {"d", {{"negotiatedRpcVersion", 1}}}}.dump();
}

/// Gives an event message.
std::string event(const std::string& type, const json& data) {
    return json{{"op", 5}, {"d", {{"eventType", type}, {"eventIntent", 4}, {"eventData", data}}}}.dump();
}

/// Gives a response to a request.
std::string response(const json& request, bool ok, const json& data = nullptr, const std::string& comment = "") {
    json status = {{"result", ok}, {"code", ok ? 100 : 600}};
    if (!comment.empty()) {
        status["comment"] = comment;
    }
    json d = {{"requestType", request["d"]["requestType"]},
              {"requestId", request["d"]["requestId"]},
              {"requestStatus", status}};
    if (!data.is_null()) {
        d["responseData"] = data;
    }
    return json{{"op", 7}, {"d", d}}.dump();
}

/// Starts a client on a fake socket.
dc::Result<ObsClient> start(Script& script, const std::string& password = "") {
    ObsOptions options;
    options.password = password;
    return ObsClient::start(std::make_unique<FakeSocket>(script), options);
}

/// The authentication string matches the example of the obs-websocket protocol.
TEST(ObsClient, AuthenticationExample) {
    EXPECT_EQ(obs_authentication("supersecretpassword", "lM1GncleQOaCu9lT1yeUZhFYnqhsLLP1G5lAGo3ixaI=",
                                 "+IxH4CnCiqpX1rM9scsNynZzbOe4KhDeYcTNS3PDaeY="),
              "1Ct943GAT+6YQUUX47Ia/ncufilbe6+oD6lY+5kaCu4=");
}

/// Identify sends the RPC version, the events and the authentication.
TEST(ObsClient, IdentifiesWithPassword) {
    Script script;
    script.incoming = {hello("salt", "challenge"), identified()};
    auto client = start(script, "secret");
    ASSERT_TRUE(client.ok()) << client.error().message;
    ASSERT_EQ(script.sent.size(), 1u);
    const json& identify = script.sent[0];
    EXPECT_EQ(identify["op"], 1);
    EXPECT_EQ(identify["d"]["rpcVersion"], 1);
    EXPECT_EQ(identify["d"]["eventSubscriptions"], events::general | events::scenes | events::outputs);
    EXPECT_EQ(identify["d"]["authentication"], obs_authentication("secret", "salt", "challenge"));
    EXPECT_EQ(client.value().server_version(), "5.5.0");
}

/// Without authentication in the hello, identify has no authentication.
TEST(ObsClient, IdentifiesWithoutPassword) {
    Script script;
    script.incoming = {hello(), identified()};
    auto client = start(script);
    ASSERT_TRUE(client.ok());
    EXPECT_FALSE(script.sent[0]["d"].contains("authentication"));
}

/// A server that asks for a password when none is set gives invalid_argument.
TEST(ObsClient, MissingPassword) {
    Script script;
    script.incoming = {hello("s", "c")};
    auto client = start(script);
    ASSERT_FALSE(client.ok());
    EXPECT_EQ(client.error().code, dc::ErrorCode::invalid_argument);
}

/// Close code 4009 gives the message for a wrong password.
TEST(ObsClient, WrongPassword) {
    Script script;
    script.incoming = {hello("s", "c")};
    script.close_code = 4009;
    auto client = start(script, "wrong");
    ASSERT_FALSE(client.ok());
    EXPECT_EQ(client.error().message, "OBS refused the password.");
}

/// A call sends the request and gives the data of the matching response. Events on the way are kept.
TEST(ObsClient, CallKeepsEvents) {
    Script script;
    script.incoming = {hello(), identified()};
    script.respond = [](const json& request, Script& s) {
        s.incoming.push_back(event("CurrentProgramSceneChanged", {{"sceneName", "Live"}}));
        s.incoming.push_back(
            json{{"op", 7}, {"d", {{"requestId", "other"}, {"requestStatus", {{"result", true}}}}}}.dump());
        s.incoming.push_back(response(
            request, true,
            {{"obsVersion", "31.0.0"}, {"obsWebSocketVersion", "5.5.0"}, {"rpcVersion", 1}, {"platform", "linux"}}));
    };
    auto client = std::move(start(script)).value();
    auto version = client.version();
    ASSERT_TRUE(version.ok()) << version.error().message;
    EXPECT_EQ(version.value().obs, "31.0.0");
    EXPECT_EQ(version.value().platform, "linux");
    const json& request = script.sent.back();
    EXPECT_EQ(request["op"], 6);
    EXPECT_EQ(request["d"]["requestType"], "GetVersion");
    auto events = client.poll(0);
    ASSERT_TRUE(events.ok());
    ASSERT_EQ(events.value().size(), 1u);
    EXPECT_EQ(events.value()[0].type, "CurrentProgramSceneChanged");
    EXPECT_EQ(events.value()[0].scene, "Live");
}

/// A refused request gives conflict with the comment of OBS.
TEST(ObsClient, RefusedRequest) {
    Script script;
    script.incoming = {hello(), identified()};
    script.respond = [](const json& request, Script& s) {
        s.incoming.push_back(response(request, false, nullptr, "No source was found."));
    };
    auto client = std::move(start(script)).value();
    auto result = client.set_program_scene("Missing");
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().code, dc::ErrorCode::conflict);
    EXPECT_NE(result.error().message.find("No source was found."), std::string::npos);
    EXPECT_EQ(script.sent.back()["d"]["requestData"]["sceneName"], "Missing");
}

/// The scene list comes in the order of the list in OBS, from the top.
TEST(ObsClient, ScenesFromTheTop) {
    Script script;
    script.incoming = {hello(), identified()};
    script.respond = [](const json& request, Script& s) {
        s.incoming.push_back(response(request, true,
                                      {{"currentProgramSceneName", "B"},
                                       {"currentPreviewSceneName", nullptr},
                                       {"scenes", json::array({{{"sceneIndex", 0}, {"sceneName", "C"}},
                                                               {{"sceneIndex", 1}, {"sceneName", "B"}},
                                                               {{"sceneIndex", 2}, {"sceneName", "A"}}})}}));
    };
    auto client = std::move(start(script)).value();
    auto scenes = client.scenes();
    ASSERT_TRUE(scenes.ok()) << scenes.error().message;
    EXPECT_EQ(scenes.value().program, "B");
    EXPECT_EQ(scenes.value().preview, "");
    EXPECT_EQ(scenes.value().scenes, (std::vector<std::string>{"A", "B", "C"}));
}

/// The output status and the stop of a recording read their fields.
TEST(ObsClient, OutputStatusAndStopRecord) {
    Script script;
    script.incoming = {hello(), identified()};
    script.respond = [](const json& request, Script& s) {
        const std::string type = request["d"]["requestType"];
        if (type == "GetRecordStatus") {
            s.incoming.push_back(response(request, true,
                                          {{"outputActive", true},
                                           {"outputPaused", true},
                                           {"outputTimecode", "00:01:00.000"},
                                           {"outputDuration", 60000},
                                           {"outputBytes", 1234567}}));
        } else if (type == "StopRecord") {
            s.incoming.push_back(response(request, true, {{"outputPath", "/videos/show.mkv"}}));
        } else {
            s.incoming.push_back(response(request, true));
        }
    };
    auto client = std::move(start(script)).value();
    auto status = client.record_status();
    ASSERT_TRUE(status.ok());
    EXPECT_TRUE(status.value().active);
    EXPECT_TRUE(status.value().paused);
    EXPECT_EQ(status.value().duration_ms, 60000);
    EXPECT_EQ(status.value().bytes, 1234567);
    EXPECT_EQ(client.stop_record().value(), "/videos/show.mkv");
    EXPECT_TRUE(client.start_stream().ok());
    EXPECT_EQ(script.sent.back()["d"]["requestType"], "StartStream");
}

/// set_text and set_input_mute send the fields of OBS.
TEST(ObsClient, TextAndMute) {
    Script script;
    script.incoming = {hello(), identified()};
    script.respond = [](const json& request, Script& s) { s.incoming.push_back(response(request, true)); };
    auto client = std::move(start(script)).value();
    ASSERT_TRUE(client.set_text("Now Playing", "Artist - Title").ok());
    const json& text = script.sent.back()["d"];
    EXPECT_EQ(text["requestType"], "SetInputSettings");
    EXPECT_EQ(text["requestData"]["inputName"], "Now Playing");
    EXPECT_EQ(text["requestData"]["inputSettings"]["text"], "Artist - Title");
    EXPECT_EQ(text["requestData"]["overlay"], true);
    ASSERT_TRUE(client.set_input_mute("Mic", true).ok());
    EXPECT_EQ(script.sent.back()["d"]["requestData"]["inputMuted"], true);
}

/// Bad request data gives invalid_argument and sends nothing.
TEST(ObsClient, BadRequestData) {
    Script script;
    script.incoming = {hello(), identified()};
    auto client = std::move(start(script)).value();
    const usize before = script.sent.size();
    EXPECT_EQ(client.call("GetVersion", "[1]").error().code, dc::ErrorCode::invalid_argument);
    EXPECT_EQ(script.sent.size(), before);
}

/// poll reads output events.
TEST(ObsClient, PollReadsOutputEvents) {
    Script script;
    script.incoming = {
        hello(), identified(),
        event("StreamStateChanged", {{"outputActive", true}, {"outputState", "OBS_WEBSOCKET_OUTPUT_STARTED"}}),
        event("RecordStateChanged", {{"outputActive", false}, {"outputState", "OBS_WEBSOCKET_OUTPUT_STOPPED"}})};
    auto client = std::move(start(script)).value();
    auto events = client.poll(10);
    ASSERT_TRUE(events.ok());
    ASSERT_EQ(events.value().size(), 2u);
    EXPECT_EQ(events.value()[0].active, true);
    EXPECT_EQ(events.value()[0].state, "OBS_WEBSOCKET_OUTPUT_STARTED");
    EXPECT_EQ(events.value()[1].active, false);
    auto none = client.poll(0);
    ASSERT_TRUE(none.ok());
    EXPECT_TRUE(none.value().empty());
}

/// A message that is not in the protocol format gives a parse error.
TEST(ObsClient, BadMessage) {
    Script script;
    script.incoming = {"not json"};
    auto client = start(script);
    ASSERT_FALSE(client.ok());
    EXPECT_EQ(client.error().code, dc::ErrorCode::parse);
}

}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/server_link.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <utility>

namespace dc::client {
namespace {

/// A client that keeps the last request and gives a prepared answer.
class FakeClient final : public net::HttpClient {
public:
    /// Gives the prepared answer.
    Result<net::HttpResponse> send(const net::HttpRequest& request) override {
        last = request;
        return answer;
    }

    net::HttpRequest last;                                  ///< The last request.
    Result<net::HttpResponse> answer{net::HttpResponse()};  ///< The next answer.
};

/// Gives the value of a header of a request, or an empty text.
std::string header(const net::HttpRequest& request, std::string_view name) {
    for (const auto& [key, value] : request.headers) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

/// Makes a response.
net::HttpResponse response(int status, std::string body) {
    net::HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

/// A link that is off, or has no address, sends nothing.
TEST(ServerLink, Off) {
    const auto client = std::make_shared<FakeClient>();
    for (const LinkSettings& settings :
         {LinkSettings{false, "http://keep", "t"}, LinkSettings{true, "", "t"}, LinkSettings{true, "///", "t"}}) {
        ServerLink link(settings, client);
        EXPECT_EQ(link.check(), LinkState::off);
        EXPECT_EQ(link.send({}).error().code, ErrorCode::unsupported);
    }
    EXPECT_TRUE(client->last.url.empty());
}

/// The check follows the server: online, refused, and away.
TEST(ServerLink, CheckFollowsTheServer) {
    const auto client = std::make_shared<FakeClient>();
    ServerLink link({true, "http://keep:8640//", "secret"}, client);
    client->answer = response(200, R"({"service": "keep", "version": "1.2"})");
    EXPECT_EQ(link.check(), LinkState::online);
    EXPECT_EQ(link.message(), "keep 1.2");
    EXPECT_EQ(client->last.url, "http://keep:8640/api/v1/status");
    EXPECT_EQ(header(client->last, "Authorization"), "Bearer secret");

    client->answer = response(401, R"({"code": "unauthorized", "message": "The token is not known."})");
    EXPECT_EQ(link.check(), LinkState::offline);
    EXPECT_EQ(link.message(), "The token is not known.");

    client->answer = Error{ErrorCode::io, "No route."};
    EXPECT_EQ(link.check(), LinkState::offline);
    EXPECT_EQ(link.state(), LinkState::offline);
    EXPECT_EQ(link.message(), "No route.");
}

/// exchange() gives each response, and send() turns a refused request into an error.
TEST(ServerLink, ErrorsOfTheServer) {
    const auto client = std::make_shared<FakeClient>();
    ServerLink link({true, "http://keep", ""}, client, "/api/v2");
    client->answer = response(404, R"({"code": "not_found", "message": "No asset."})");
    ApiRequest request;
    request.method = "DELETE";
    request.path = "/assets/7";
    request.headers = {{"Authorization", "Bearer other"}};
    const auto raw = link.exchange(request);
    ASSERT_TRUE(raw.ok());
    EXPECT_EQ(raw.value().status, 404);
    EXPECT_EQ(client->last.url, "http://keep/api/v2/assets/7");
    EXPECT_EQ(client->last.method, "DELETE");
    EXPECT_EQ(header(client->last, "Authorization"), "Bearer other");
    EXPECT_EQ(link.send(request).error().code, ErrorCode::not_found);
}

/// A download goes to a file with the token.
TEST(ServerLink, Download) {
    const auto client = std::make_shared<FakeClient>();
    client->answer = response(200, "abc");
    ServerLink link({true, "http://keep", "secret"}, client);
    const auto file = std::filesystem::temp_directory_path() / "dc_server_link_download.bin";
    ApiRequest request;
    request.path = "/files/7/content";
    const auto done = link.download(request, file);
    ASSERT_TRUE(done.ok()) << done.error().message;
    EXPECT_EQ(std::filesystem::file_size(file), 3U);
    EXPECT_EQ(client->last.url, "http://keep/api/v1/files/7/content");
    EXPECT_EQ(header(client->last, "Authorization"), "Bearer secret");
    std::filesystem::remove(file);
    ServerLink off({}, client);
    EXPECT_EQ(off.download(request, file).error().code, ErrorCode::unsupported);
}

/// A derived link can refuse the wrong kind of server.
TEST(ServerLink, WrongServer) {
    /// A link that accepts only Backline.
    class Backline final : public ServerLink {
    public:
        using ServerLink::ServerLink;

    protected:
        /// Looks for the name.
        Result<std::string> read_status(const std::string& body) override {
            if (body.find("backline") == std::string::npos) {
                return fail(ErrorCode::unsupported, "This is not Backline.");
            }
            return std::string("Backline");
        }
    };
    const auto client = std::make_shared<FakeClient>();
    client->answer = response(200, R"({"service": "keep"})");
    Backline link({true, "http://keep", ""}, client);
    EXPECT_EQ(link.check(), LinkState::offline);
    EXPECT_EQ(link.message(), "This is not Backline.");
}

}  // namespace
}  // namespace dc::client

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/live_link.hpp>
#include <deckcast/client/pairing.hpp>
#include <deckcast/net/http.hpp>
#include <deckcast/server/accounts.hpp>
#include <deckcast/server/local_server.hpp>
#include <deckcast/server/screen_desk.hpp>

#include <benchmark/benchmark.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../tests/sample_api.hpp"

namespace dc::server {
namespace {

/// Drops the messages.
class Nowhere final : public LiveConnection {
public:
    /// Makes a connection of a caller with an ID.
    explicit Nowhere(s64 id = 0) { caller_.id = id; }
    /// Counts the bytes.
    void send(std::string_view message) override { bytes += message.size(); }
    /// Has nothing to close.
    void close(CloseCode /*code*/, std::string_view /*why*/) override {}
    /// Gives the caller.
    const Caller& caller() const noexcept override { return caller_; }

    usize bytes{0};  ///< The number of bytes.

private:
    Caller caller_;
};

/// Makes 40 routes with the forms of the API of Keep.
std::vector<Route> many_routes() {
    std::vector<Route> routes;
    const Handler handler = [](const Caller&, const HttpRequest&) { return HttpReply::empty(); };
    for (const char* name : {"assets", "files", "storages", "hosts", "jobs", "uploads", "changes", "users"}) {
        const std::string base = std::string("/api/v1/") + name;
        for (const auto& [method, end] : {std::pair{"GET", ""}, std::pair{"POST", ""}, std::pair{"GET", "/{id}"},
                                          std::pair{"PUT", "/{id}"}, std::pair{"GET", "/{id}/content"}}) {
            routes.push_back(Route{method, base + end, "", handler});
        }
    }
    return routes;
}

/// Compares a path with a pattern, one part after the other.
bool matches(std::string_view pattern, std::string_view path) {
    while (!pattern.empty() && !path.empty()) {
        pattern.remove_prefix(1);
        path.remove_prefix(1);
        const std::string_view want = pattern.substr(0, pattern.find('/'));
        const std::string_view part = path.substr(0, path.find('/'));
        if (!want.starts_with('{') && want != part) {
            return false;
        }
        pattern.remove_prefix(want.size());
        path.remove_prefix(part.size());
    }
    return pattern.empty() && path.empty();
}

/// Finds a route in the tree of the router.
void BM_RouterTree(benchmark::State& state) {
    Router router;
    for (Route& route : many_routes()) {
        router.add(std::move(route));
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(router.find("GET", "/api/v1/users/12345/content"));
    }
}
BENCHMARK(BM_RouterTree);

/// Finds the same route in a list, to compare with the tree.
void BM_RouterList(benchmark::State& state) {
    const auto routes = many_routes();
    for (auto _ : state) {
        const Route* found = nullptr;
        for (const Route& route : routes) {
            if (route.method == "GET" && matches(route.pattern, "/api/v1/users/12345/content")) {
                found = &route;
                break;
            }
        }
        benchmark::DoNotOptimize(found);
    }
}
BENCHMARK(BM_RouterList);

/// Checks a token in the database.
void BM_TokenCheck(benchmark::State& state) {
    test::TestTokens tokens;
    TokenSignIn sign_in(TokenStore("test"), connections_of(*tokens.pool));
    const HttpRequest request = test::request("GET", "/", tokens.reader);
    for (auto _ : state) {
        benchmark::DoNotOptimize(sign_in.sign_in(request));
    }
}
BENCHMARK(BM_TokenCheck);

/// Runs a request with a token through all the checks, with no network.
void BM_LocalRequest(benchmark::State& state) {
    test::TestTokens tokens;
    LocalServer server(test::sample_api(tokens));
    (void)server.start();
    const HttpRequest request = test::request("GET", "/api/v1/items/3", tokens.reader);
    for (auto _ : state) {
        benchmark::DoNotOptimize(server.send(request));
    }
}
BENCHMARK(BM_LocalRequest)->UseRealTime();

/// The one web server of the benchmarks. The framework can run only one time in a process.
struct Web {
    test::TestTokens tokens;             ///< The tokens.
    LiveHub hub;                         ///< The open live connections.
    std::unique_ptr<HttpServer> server;  ///< The server.

    /// Starts the server with a live route that does nothing with the messages.
    Web() {
        Api api = test::sample_api(tokens);
        LiveRoute route;
        route.path = "/api/v1/live";
        route.on_open = [this](const LivePtr& c) { hub.add(c); };
        route.on_close = [this](const LivePtr& c) { hub.remove(c); };
        api.live.push_back(std::move(route));
        server = make_web_server(std::move(api), {}).value();
        (void)server->start();
    }
};

/// Gives the web server. The first call starts it.
Web& web() {
    static Web only;
    return only;
}

/// Sends a request with a token through the network of this computer, on one connection.
void BM_WebRequest(benchmark::State& state) {
    if (!has_web_server()) {
        state.SkipWithMessage("This build has no web server.");
        return;
    }
    const auto client = net::make_curl_client({});
    net::HttpRequest request;
    request.url = "http://127.0.0.1:" + std::to_string(web().server->port()) + "/api/v1/items/3";
    request.headers = {{"Authorization", "Bearer " + web().tokens.reader}};
    for (auto _ : state) {
        const auto response = client->send(request);
        if (!response || response.value().status != 200) {
            state.SkipWithError("The request failed.");
            break;
        }
    }
}
BENCHMARK(BM_WebRequest)->UseRealTime();

/// Finds the person of a session, with a role on 10 channels. Each request of a person does it.
void BM_SessionCheck(benchmark::State& state) {
    test::TestTokens tokens;
    const auto lease = tokens.pool->acquire().value();
    const AccountStore accounts("test");
    const SessionStore sessions("test");
    const s64 id = accounts.create(*lease, "anna", "Anna", PasswordHash::make("correct horse").value()).value();
    for (s64 channel = 1; channel <= 10; ++channel) {
        (void)accounts.set_role(*lease, id, channel, "reader");
    }
    const std::string session = sessions.open(*lease, accounts.find(*lease, id).value()).value();
    for (auto _ : state) {
        benchmark::DoNotOptimize(sessions.find(*lease, session));
    }
}
BENCHMARK(BM_SessionCheck);

/// Sends one message to all the screens through the network of this computer. The time ends when the last screen has
/// it.
void BM_LiveToAll(benchmark::State& state) {
    if (!has_web_server()) {
        state.SkipWithMessage("This build has no web server.");
        return;
    }
    const auto count = static_cast<usize>(state.range(0));
    std::atomic<usize> received{0};
    std::vector<std::unique_ptr<client::LiveLink>> screens;
    for (usize i = 0; i < count; ++i) {
        client::LiveSettings settings;
        settings.url = "http://127.0.0.1:" + std::to_string(web().server->port());
        settings.token = web().tokens.reader;
        screens.push_back(std::make_unique<client::LiveLink>(
            settings, client::LiveEvents{[&received](std::string_view) { ++received; }, {}}));
        screens.back()->start();
    }
    while (web().hub.callers().size() < count) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const std::string message(300, 'x');  // The size of a screen layout with a few zones.
    for (auto _ : state) {
        received = 0;
        web().hub.send(message);
        while (received < count) {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }
    screens.clear();
    while (!web().hub.callers().empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
BENCHMARK(BM_LiveToAll)->Arg(1)->Arg(100)->UseRealTime()->Unit(benchmark::kMicrosecond);

/// Gives a layout to 100 screens: writes the message one time and sends it on the thread of the program.
void BM_ScreenDesk(benchmark::State& state) {
    test::TestTokens tokens;
    ScreenDesk desk({"Vox", "vox", "key"}, connections_of(*tokens.pool));
    Api api;
    desk.add_to(api);
    const LiveRoute& route = api.live.back();
    for (int i = 0; i < 100; ++i) {
        route.on_open(std::make_shared<Nowhere>(i + 1));
    }
    const client::ScreenLayout layout{0, {{{}, client::TextContent{"Next: Ana", "Song"}}}};
    for (auto _ : state) {
        benchmark::DoNotOptimize(desk.show_all(layout));
    }
}
BENCHMARK(BM_ScreenDesk)->Unit(benchmark::kMicrosecond);

/// Gives one message to the send functions of 100 connections, as the program does on its own thread.
void BM_LiveHub(benchmark::State& state) {
    LiveHub hub;
    for (int i = 0; i < 100; ++i) {
        hub.add(std::make_shared<Nowhere>());
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(hub.send("message"));
    }
}
BENCHMARK(BM_LiveHub);

/// Makes the key of a pairing. It must be slow, so that a computer cannot try many codes.
void BM_PairingKey(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(client::PairingKey::make("K7QM3XPD", "nonce"));
    }
}
BENCHMARK(BM_PairingKey)->Unit(benchmark::kMillisecond);

}  // namespace
}  // namespace dc::server

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/http.hpp>
#include <deckcast/server/local_server.hpp>

#include <benchmark/benchmark.h>

#include <string>
#include <utility>
#include <vector>

#include "../tests/sample_api.hpp"

namespace dc::server {
namespace {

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

/// Sends a request with a token through the network of this computer, on one connection.
void BM_WebRequest(benchmark::State& state) {
    if (!has_web_server()) {
        state.SkipWithMessage("This build has no web server.");
        return;
    }
    // The framework can run only one time, and Google Benchmark calls this function more than once.
    static test::TestTokens tokens;
    static const auto server = [] {
        auto made = make_web_server(test::sample_api(tokens), {}).value();
        (void)made->start();
        return made;
    }();
    const auto client = net::make_curl_client({});
    net::HttpRequest request;
    request.url = "http://127.0.0.1:" + std::to_string(server->port()) + "/api/v1/items/3";
    request.headers = {{"Authorization", "Bearer " + tokens.reader}};
    for (auto _ : state) {
        const auto response = client->send(request);
        if (!response || response.value().status != 200) {
            state.SkipWithError("The request failed.");
            break;
        }
    }
}
BENCHMARK(BM_WebRequest)->UseRealTime();

}  // namespace
}  // namespace dc::server

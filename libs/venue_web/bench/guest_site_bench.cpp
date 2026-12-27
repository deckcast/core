// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "../tests/site_test_util.hpp"

#include <benchmark/benchmark.h>

#include <memory>
#include <string>
#include <vector>

namespace dc::venue_web {
namespace {

/// A server with no network and a number of phones, which each have a name, a request or a vote, and a song to sing.
struct Crowd {
    /// Makes the phones.
    explicit Crowd(s64 phones) : sample("venue_web_bench") {
        server::Api api;
        sample.site->add_routes(api.router);
        web = std::make_unique<server::LocalServer>(std::move(api));
        (void)web->start();
        for (s64 i = 0; i < phones; ++i) {
            const std::string cookie = test::cookie_of(web->send(test::request("GET", "/state")).headers);
            const std::string track = R"({"track":)" + std::to_string(i % 100 + 1) + "}";
            for (const auto& [path, body] : {std::pair<const char*, std::string>{"/name", R"({"name":"Maya"})"},
                                             {"/songs", track},
                                             {"/singing", track}}) {
                auto r = test::request("POST", path, cookie);
                r.body = body;
                (void)web->send(std::move(r));
            }
            cookies.push_back(cookie);
        }
    }

    test::SampleSite sample;
    std::unique_ptr<server::LocalServer> web;
    std::vector<std::string> cookies;
};

/// Measures the state for one phone. Each phone asks for it every 5 seconds, so 1,000 phones ask 200 times a second.
/// The clock moves as it does with this number of phones, so the shared data is read again once a second.
void BM_GuestState(benchmark::State& state) {
    Crowd crowd(state.range(0));
    usize next = 0;
    for (auto _ : state) {
        crowd.sample.now_ms += 5000 / state.range(0);
        benchmark::DoNotOptimize(
            crowd.web->send(test::request("GET", "/state", crowd.cookies[next++ % crowd.cookies.size()])));
    }
}
BENCHMARK(BM_GuestState)->Arg(50)->Arg(200)->Arg(1000)->Unit(benchmark::kMicrosecond);

/// Measures the search of one phone.
void BM_GuestSearch(benchmark::State& state) {
    Crowd crowd(1);
    for (auto _ : state) {
        benchmark::DoNotOptimize(crowd.web->send(test::request("GET", "/songs?find=artist%201")));
    }
}
BENCHMARK(BM_GuestSearch)->Unit(benchmark::kMicrosecond);

}  // namespace
}  // namespace dc::venue_web

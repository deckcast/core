// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/object/crypto.hpp>
#include <deckcast/object/sigv4.hpp>

#include <benchmark/benchmark.h>

#include <chrono>
#include <string>

using dc::s64;
using dc::usize;

namespace {

/// The SHA-256 of 1 MiB: each part of an upload needs it two times (the payload hash and the checksum).
void BM_Sha256(benchmark::State& state) {
    std::string data(usize{1} << 20U, '\0');
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<char>(i * 31U);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::object::sha256(data));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(data.size()));
}
BENCHMARK(BM_Sha256);

/// The signature of one request: a scan of a large bucket signs one request for each 1000 keys.
void BM_SignRequest(benchmark::State& state) {
    const dc::object::Credentials keys{"AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY", ""};
    const auto time = std::chrono::system_clock::now();
    for (auto _ : state) {
        dc::net::HttpRequest request;
        request.url = "https://media.s3.eu-west-1.amazonaws.com/?list-type=2&max-keys=1000&prefix=deckcast%2F";
        benchmark::DoNotOptimize(
            dc::object::sign_request(request, keys, "eu-west-1", dc::object::empty_payload_sha256, time));
    }
}
BENCHMARK(BM_SignRequest);

}  // namespace

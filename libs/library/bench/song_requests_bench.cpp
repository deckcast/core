// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/library/song_requests.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace {

using dc::s64;
using dc::library::RequestStore;

/// Makes the request of a guest for a track.
dc::library::SongRequest request_of(s64 guest, s64 track) {
    dc::library::SongRequest r;
    r.guest = "phone-" + std::to_string(guest);
    r.track = track;
    r.title = "Song " + std::to_string(track);
    r.artist = "Artist";
    r.at_ms = 1'766'700'000'000 + guest;
    return r;
}

/// A list in a database file, with one request of each guest. Each song has 4 guests. Removes the file at the end.
class RequestFile {
public:
    /// Makes the file.
    explicit RequestFile(s64 guests) : path_(std::filesystem::temp_directory_path() / "dc_bench_requests.db") {
        remove();
        dc::db::Config config;
        config.file = path_;
        store = std::move(RequestStore::open(config, "floor")).value();
        auto t = dc::db::Transaction::begin(store->connection());
        for (s64 guest = 0; guest < guests; ++guest) {
            (void)store->request(request_of(guest, guest % (guests / 4) + 1), {});
        }
        (void)t.value().commit();
    }

    RequestFile(const RequestFile&) = delete;
    RequestFile& operator=(const RequestFile&) = delete;

    /// Closes and removes the file.
    ~RequestFile() {
        store.reset();
        remove();
    }

    std::unique_ptr<RequestStore> store;  ///< The list.

private:
    /// Removes the file and the files of its log.
    void remove() const {
        for (const char* end : {"", "-wal", "-shm"}) {
            std::error_code ignored;
            std::filesystem::remove(path_.string() + end, ignored);
        }
    }

    std::filesystem::path path_;
};

/// Adds a request, or a vote for the same song. The argument is the number of the guests in the list.
void BM_SongRequest(benchmark::State& state) {
    const RequestFile file(state.range(0));
    s64 guest = state.range(0);
    for (auto _ : state) {
        benchmark::DoNotOptimize(file.store->request(request_of(guest, guest / 4 + 1), {}));
        ++guest;
    }
}
BENCHMARK(BM_SongRequest)->Arg(200)->Arg(1000)->Unit(benchmark::kMicrosecond);

/// Reads the open requests, as the page of the guests does after each change.
void BM_OpenRequests(benchmark::State& state) {
    const RequestFile file(state.range(0));
    for (auto _ : state) {
        benchmark::DoNotOptimize(file.store->open_requests());
    }
}
BENCHMARK(BM_OpenRequests)->Arg(200)->Arg(1000)->Arg(10000)->Unit(benchmark::kMicrosecond);

/// Reads the votes of one guest.
void BM_VotesOfAGuest(benchmark::State& state) {
    const RequestFile file(state.range(0));
    for (auto _ : state) {
        benchmark::DoNotOptimize(file.store->votes_of("phone-7"));
    }
}
BENCHMARK(BM_VotesOfAGuest)->Arg(1000)->Unit(benchmark::kMicrosecond);

}  // namespace

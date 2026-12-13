// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/assets/hash.hpp>
#include <deckcast/assets/identity.hpp>
#include <deckcast/assets/paths.hpp>
#include <deckcast/assets/scan.hpp>
#include <deckcast/assets/store.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>

#include <deckcast/assets/removable.hpp>

#include <benchmark/benchmark.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

using dc::s64;
using dc::usize;

namespace {

using namespace dc::assets;  // NOLINT(google-build-using-namespace): the benchmark uses many names.

/// A store in memory with one host, three storages with mounts that the host checked (a NAS, an
/// archive and the cache of the host), and n files. Each file has a replica on the NAS, every
/// second file a replica in the archive, and every fourth file a replica in the cache.
struct Fixture {
    std::unique_ptr<AssetStore> store;  ///< The store.
    HostId host{0};                     ///< The host.
    std::vector<FileId> files;          ///< The files.
};

/// Makes the fixture. The mounts are set online directly, so that no folder is necessary.
Fixture make_fixture(int n) {
    Fixture f;
    f.store = std::move(AssetStore::open(dc::db::Config{})).value();
    f.host = f.store->register_host(Host{0, make_uuid(), "Engine 1", "engine", 0}).value();
    const StorageId nas =
        f.store->add_storage(Storage{0, {}, "NAS", StorageKind::network, purpose_library, 10, false, {}}).value();
    const StorageId archive =
        f.store->add_storage(Storage{0, {}, "Archive", StorageKind::network, purpose_archive, 50, false, {}}).value();
    const StorageId cache =
        f.store->add_storage(Storage{0, {}, "Cache", StorageKind::local, purpose_cache, 100, false, f.host}).value();
    for (StorageId s : {nas, archive, cache}) {
        (void)f.store->set_mount(Mount{f.host, s, "/mnt/" + std::to_string(s)});
    }
    (void)f.store->connection().run("UPDATE asset_mount SET state = 1");
    f.store->reload_mounts();
    auto t = dc::db::Transaction::begin(f.store->connection());
    for (int i = 0; i < n; ++i) {
        const AssetId asset =
            f.store->add_asset(Asset{0, {}, AssetKind::audio, "Song " + std::to_string(i), AssetState::active, 0, 0})
                .value();
        AssetFile file;
        file.asset = asset;
        const FileId id = f.store->add_file(file).value();
        const std::string path = "Music/" + std::to_string(i % 100) + "/" + std::to_string(i) + ".flac";
        (void)f.store->add_replica(Replica{0, id, nas, path});
        if (i % 2 == 0) {
            (void)f.store->add_replica(Replica{0, id, archive, path});
        }
        if (i % 4 == 0) {
            (void)f.store->add_replica(Replica{0, id, cache, path});
        }
        f.files.push_back(id);
    }
    (void)t.value().commit();
    return f;
}

/// Measures resolve() of one file in 100,000 files, as an engine does for each rundown item.
void BM_Resolve(benchmark::State& state) {
    auto f = make_fixture(100000);
    usize i = 0;
    for (auto _ : state) {
        auto r = f.store->resolve(f.files[i % f.files.size()], f.host);
        benchmark::DoNotOptimize(r);
        i += 7919;
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_Resolve);

/// Measures resolve_many() of 500 files in 100,000 files: a day of rundown or an Auto DJ pool.
void BM_ResolveMany(benchmark::State& state) {
    auto f = make_fixture(100000);
    std::vector<FileId> batch;
    for (usize i = 0; i < 500; ++i) {
        batch.push_back(f.files[(i * 7919) % f.files.size()]);
    }
    for (auto _ : state) {
        auto r = f.store->resolve_many(batch, f.host);
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations() * 500);
}
BENCHMARK(BM_ResolveMany);

/// Measures find_assets() with two words and a page of 100 in 100,000 assets, as a client searches.
void BM_FindAssets(benchmark::State& state) {
    auto f = make_fixture(100000);
    AssetQuery query;
    query.text = "song 12";
    for (auto _ : state) {
        auto r = f.store->find_assets(query);
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_FindAssets);

/// Measures add_asset(), add_file() and add_replica() for 1000 assets in one transaction, as an
/// import or a scan does.
void BM_AddAssets(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        auto f = make_fixture(0);
        state.ResumeTiming();
        auto t = dc::db::Transaction::begin(f.store->connection());
        for (int i = 0; i < 1000; ++i) {
            const AssetId asset =
                f.store->add_asset(Asset{0, {}, AssetKind::audio, "Song", AssetState::active, 0, 0}).value();
            AssetFile file;
            file.asset = asset;
            const FileId id = f.store->add_file(file).value();
            (void)f.store->add_replica(Replica{0, id, 1, "Music/" + std::to_string(i) + ".flac"});
        }
        (void)t.value().commit();
    }
    state.SetItemsProcessed(state.iterations() * 1000);
}
BENCHMARK(BM_AddAssets);

/// Measures normalize_rel_path() of a typical path from Windows.
void BM_NormalizePath(benchmark::State& state) {
    const std::string path = "Music\\House\\Artist - Album (2026)\\.\\07 Artist - Title (Extended Mix).flac";
    for (auto _ : state) {
        auto r = normalize_rel_path(path);
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_NormalizePath);

/// Measures the BLAKE3 hash of 1 MiB in memory. The scan and the copier hash each file.
void BM_Blake3(benchmark::State& state) {
    const std::vector<std::byte> data(usize{1} << 20U, std::byte{0x5A});
    for (auto _ : state) {
        Blake3 hash;
        hash.update(data);
        benchmark::DoNotOptimize(hash.digest());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(data.size()));
}
BENCHMARK(BM_Blake3);

/// Measures a scan with no hashes of a storage with 2000 small files that have replicas and did
/// not change: the walk and the compare step.
void BM_ScanUnchanged(benchmark::State& state) {
    const auto root = std::filesystem::temp_directory_path() / ("dc_assets_bench_" + make_uuid().substr(0, 8));
    std::filesystem::create_directories(root);
    auto store = std::move(AssetStore::open(dc::db::Config{})).value();
    const HostId host = store->register_host(Host{0, make_uuid(), "Ingest", "ingest", 0}).value();
    const StorageId nas =
        store->add_storage(Storage{0, {}, "NAS", StorageKind::network, purpose_library, 10, false, {}}).value();
    (void)store->prepare_root(nas, root);
    (void)store->set_mount(Mount{host, nas, dc::path_to_utf8(root)});
    for (int i = 0; i < 2000; ++i) {
        const auto folder = root / std::to_string(i % 50);
        std::filesystem::create_directories(folder);
        std::ofstream(folder / (std::to_string(i) + ".flac")) << i;
    }
    ScanOptions register_new;
    register_new.register_new = true;
    (void)scan_storage(*store, nas, host, register_new);
    for (auto _ : state) {
        auto r = scan_storage(*store, nas, host);
        benchmark::DoNotOptimize(r);
    }
    state.SetItemsProcessed(state.iterations() * 2000);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}
BENCHMARK(BM_ScanUnchanged)->Unit(benchmark::kMillisecond);

}  // namespace

/// Removes and connects again a USB drive that has a storage, in a store with 10,000 files. A DJ program
/// does this on each event of the drive watcher, so the tracks go offline and come back at once.
void BM_DetachAttachDrive(benchmark::State& state) {
    auto f = make_fixture(10000);
    const auto drive = std::filesystem::temp_directory_path() / "dc_assets_bench_drive";
    std::filesystem::create_directories(drive);
    const StorageId stick =
        f.store->add_storage(Storage{0, {}, "Stick", StorageKind::removable, purpose_library, 50, false, {}}).value();
    (void)f.store->prepare_root(stick, drive);
    (void)f.store->set_mount(Mount{f.host, stick, dc::path_to_utf8(drive)});
    for (auto _ : state) {
        auto offline = detach_drive(*f.store, f.host, drive);
        auto online = attach_drive(*f.store, f.host, drive);
        benchmark::DoNotOptimize(offline);
        benchmark::DoNotOptimize(online);
    }
    std::error_code ec;
    std::filesystem::remove_all(drive, ec);
}
BENCHMARK(BM_DetachAttachDrive)->Unit(benchmark::kMicrosecond);

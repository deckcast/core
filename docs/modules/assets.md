# dc_assets

`dc_assets` is layer 3 of core. It keeps the locations of asset files (audio, video, images, graphics templates and documents) on more than one storage: disks of playout servers, NAS shares, removable drives and engine caches. It finds the copy of a file that a host can read. It uses `dc_base` and `dc_db`.

[specs/asset-storage.md](../specs/asset-storage.md) is the specification. This document is the reference of the API of phase A1.

An `AssetStore` is for one thread at a time, as its connection is. It is not for the audio thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/assets/types.hpp` | `Host`, `Storage`, `Mount`, `Asset`, `AssetFile`, `Replica`, their enums and IDs |
| `deckcast/assets/paths.hpp` | `normalize_rel_path`, `is_valid_rel_path`, `portable_problems`, `join_root` and `relative_to_root` |
| `deckcast/assets/identity.hpp` | `make_uuid`, `load_host_identity`, `save_host_identity`, `read_marker` and `write_marker` |
| `deckcast/assets/store.hpp` | `AssetStore`, `ResolveOptions`, `Resolved` and `MountCheck` |

## Open

`AssetStore::open(config, origin)` or `AssetStore::open(connection, origin)` opens the store and runs the migrations of the module `assets`. Use the shared database of the programs:

```cpp
auto profile = dc::db::find_profile();
auto connection = dc::db::open_profile(profile.value());
auto store = dc::assets::AssetStore::open(std::move(connection).value(), "air");
```

All `dc_db` back ends have the schema.

## Set up a host

Do these steps when the program starts:

1. Get the identity of the host with `load_host_identity()`. The first call writes `host.json`.
2. Call `register_host()` with the UUID, a name and a role. It gives the host ID.
3. Call `check_mounts(host)`. Do it again from time to time, for example each 60 s.

```cpp
auto identity = dc::assets::load_host_identity();
auto host = store->register_host({0, identity.value().uuid, identity.value().name, "engine", 0});
auto checks = store->check_mounts(host.value());
```

`load_host_identity()` reads `DECKCAST_HOST_ID`, then `host.json` in the settings folder for all users, then `host.json` in the data folder of the user. A service that runs as a system account uses the file for all users. Write it with `save_host_identity()`.

## Storages and mounts

`add_storage()` adds a storage. An empty UUID gives a new UUID. The kinds are `local`, `network` and `removable`. The kind `object` is reserved and gives `invalid_argument`. `purposes` is a set of `Purpose` flags.

`set_mount()` tells where a host finds a storage. The root is a path on that host, in UTF-8: `/mnt/media`, `D:\Media` or `\\nas\media`.

`prepare_root(storage, root)` writes the marker `.deckcast-storage.json` to a root that has none. Do it one time for each storage, from one host that can write to it.

`check_mounts(host)` reads the marker of each enabled mount of the host:

| State | Condition |
| --- | --- |
| `online` | The marker has the UUID of the storage. |
| `offline` | The root or the marker does not exist, or cannot be read. |
| `mismatch` | The marker has the UUID of a different storage. |

A change of the root makes the state `unknown` until the next check.

`remove_storage()` gives `conflict` when the storage has replicas. `remove_host()` removes the mounts of the host, and the storages that it owns stay with no owner.

## Assets, files and replicas

| Function | Effect |
| --- | --- |
| `add_asset()` | Adds an asset. An empty UUID gives a new UUID. A zero `created_ms` gives now. |
| `add_file()` | Adds a file (rendition) to an asset. The role and name are unique in the asset. |
| `add_replica()` | Adds a copy of a file on a storage. The store keeps the relative path in the normal form. |
| `set_replica_state()` | Sets the state, and optionally the size, time and verified time. |
| `move_replica()` | Changes the relative path. |
| `touch_replica()`, `pin_replica()` | Set the last use and the pin. They record no change in the change log. |
| `find_assets()` | Gives one page of assets, ordered by ID. `AssetQuery` filters by the words of the title (case of ASCII letters ignored), kind, state and storage. `after` is the last ID of the previous page; `limit` is 1 to 500. |
| `remove_asset()` | Removes the asset, its files and their replicas from the database. The files on the storages stay. |

A file has at most one replica on a storage. Two replicas of a storage cannot have the same path.

## Relative paths

`normalize_rel_path()` changes `\` to `/` and removes `.` names and double separators. A path that is empty, absolute, has a drive letter, a URL scheme, a `..` name or a control character, or is not UTF-8, gives `invalid_argument`. The maximum is 400 characters, and 255 bytes for one name. The index keys of the database servers set the limit: Firebird with a page size of 8 KiB permits about 400 characters in the unique key (storage, path).

`portable_problems()` gives the problems that stop Windows from opening a path. They are warnings: the store keeps the path.

## Resolve

`resolve(file, host)` gives the path of the best replica that the host can read. A replica is a candidate when its state is `present` or `changed`, and the host has an enabled mount of its storage that is `online`. With `ResolveOptions::allow_unknown`, a mount that was not checked yet is also a candidate.

The order is:

1. A `local` or `removable` storage that the host owns.
2. A storage with the purpose `cache`.
3. The lower `priority`.
4. The lower storage ID.

With `Verify::exists`, resolve checks that the file exists and tries the next candidate when it does not. When no replica is readable, resolve gives `not_found`. `sources(file)` then gives the storages that have a copy.

`resolve_many(files, host)` resolves many files with one query for each 100 files. The result has one entry for each file, in the same order.

The store keeps the mounts of each host in memory for resolve. A change of a mount or a storage through the store reads them again. When the change log has a change of the entity `storage` or `mount` from a different program, call `reload_mounts()`.

## Shared database

The module is `assets`. Each change records a row in the change log, in the same transaction:

| Entity | Entity ID | Changes |
| --- | --- | --- |
| `host` | host | `insert` and `update` of `register_host()`, `remove` |
| `storage` | storage | `insert`, `update`, `remove` |
| `mount` | host | All changes of the mounts of the host, and a change of a state in `check_mounts()` |
| `asset` | asset | `insert`, `update`, `remove`. A change of a file is an `update` of its asset. |
| `replica` | replica | `insert`, `update` (state or path), `remove` |

## Schema

All back ends have the same tables and columns: `asset_host`, `asset_storage`, `asset_mount`, `asset`, `asset_file` and `asset_replica`. The schemas are in `libs/assets/src/schema.cpp`. The foreign keys cascade only from `asset` to `asset_file` to `asset_replica`, because SQL Server refuses two cascade paths to one table. The store removes the mounts of a host or storage first.

Relative paths, UUIDs and file names use a binary collation on MySQL and SQL Server, so that case counts on all back ends.

## Benchmarks

`dc_assets_bench` measures `resolve()` of one file in 100,000 files with three storages, `resolve_many()` of 500 files, `find_assets()` with two words and a page of 100 in 100,000 assets, `add_asset()` with a file and a replica for 1000 assets in one transaction, and `normalize_rel_path()`. On a 2024 x86-64 CPU with SQLite in memory, `resolve()` takes about 3 µs.

## Tests

The store and resolve tests run on each back end: SQLite in memory, and each server that a `DC_TEST_*` variable names (see [db.md](db.md#test-servers)). The tests have the ctest resource lock `database_servers`.

## Not in this version

Scan and reconcile, hashes, the library link, copy plans, the copier and the cache policy come in phases A2 and A3. See section 13 of the specification.

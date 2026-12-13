# dc_assets

`dc_assets` is layer 3 of core. It keeps the locations of asset files (audio, video, images, graphics templates and documents) on more than one storage: disks of playout servers, NAS shares, removable drives and engine caches. It finds the copy of a file that a host can read. It uses `dc_base`, `dc_db`, `dc_object` (when the build has `dc_net`) and BLAKE3 (CC0).

[specs/asset-storage.md](../specs/asset-storage.md) is the specification. This document is the reference of the API of phases A1, A2, A3 and A5.

An `AssetStore` is for one thread at a time, as its connection is. It is not for the audio thread. The scan, the check of the hashes and the adoption read files and can take a long time: run them on a worker thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/assets/types.hpp` | `Host`, `Storage`, `Mount`, `Asset`, `AssetFile`, `Replica`, their enums and IDs |
| `deckcast/assets/paths.hpp` | `normalize_rel_path`, `is_valid_rel_path`, `portable_problems`, `join_root` and `relative_to_root` |
| `deckcast/assets/identity.hpp` | `make_uuid`, `load_host_identity`, `save_host_identity`, `read_marker` and `write_marker` |
| `deckcast/assets/store.hpp` | `AssetStore`, `ResolveOptions`, `Resolved` and `MountCheck` |
| `deckcast/assets/hash.hpp` | `Blake3`, `hash_file` and `is_blake3_text` |
| `deckcast/assets/copy.hpp` | `plan_copies`, `run_copy`, `run_copies`, `make_room`, `bundle_hash`, `bundle_manifest`, and their options and reports |
| `deckcast/assets/scan.hpp` | `scan_storage`, `verify_storage`, `verify_replica`, `adopt_tracks`, `kind_of_path` and their options and reports |
| `deckcast/assets/object.hpp` | `ObjectAccess`, `check_object_mounts`, `prepare_object_root`, `scan_object_storage`, `run_object_copy`, `run_object_copies`, `clean_object_uploads` and `presign_replica`. Only when `DC_ASSETS_WITH_OBJECT` is 1. |
| `deckcast/assets/storage_files.hpp` | `StorageFile`, `put_storage_file`, `get_storage_file`, `list_storage_files`, `remove_storage_file`, `stat_storage_file` and `read_storage_range` |
| `deckcast/assets/ingest.hpp` | `IngestRequest`, `IngestResult` and `ingest_file` |
| `deckcast/assets/content.hpp` | `FileContent`, `find_content`, `ByteRange`, `parse_range_header`, `content_range_value`, `digest_header_value` and `parse_digest_header` |
| `deckcast/assets/removable.hpp` | `attach_drive`, `detach_drive`, `AttachOptions`, `AttachedStorage` and `root_contains`: removable drives that are connected and removed |
| `deckcast/assets/volume.hpp` | `VolumeHealth`, `VolumeCheck`, `check_volume`, `VolumeSyncPlan` and `plan_volume_sync` |
| `deckcast/assets/remote.hpp` | `RemoteSource` and `run_remote_copy`. Only when `DC_ASSETS_WITH_NET` is 1. |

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

`add_storage()` adds a storage. An empty UUID gives a new UUID. The kinds are `local`, `network`, `removable` and `object`. `purposes` is a set of `Purpose` flags: `library`, `ingest`, `cache`, `archive`, `proxy` and `backup`.

`set_mount()` tells where a host finds a storage. The root is a path on that host, in UTF-8: `/mnt/media`, `D:\Media` or `\\nas\media`.

`prepare_root(storage, root)` writes the marker `.deckcast-storage.json` to a root that has none. Do it one time for each storage, from one host that can write to it.

`check_mounts(host)` reads the marker of each enabled mount of the host:

| State | Condition |
| --- | --- |
| `online` | The marker has the UUID of the storage. |
| `offline` | The root or the marker does not exist, or cannot be read. |
| `mismatch` | The marker has the UUID of a different storage. |

A change of the root makes the state `unknown` until the next check.

### Removable drives

`deckcast/assets/removable.hpp` has two functions for the events of `dc::fs::DriveWatcher`. `attach_drive(store, host, root)` reads the markers on a drive that was connected, moves the mounts of the host to the root of each marker (a drive letter can change) and makes them online. A marker of an unknown storage adds a `removable` storage when `AttachOptions::add_unknown` is true. A drive with no marker gives an empty list. `detach_drive(store, host, root)` makes the mounts on a removed drive offline at once. The replicas do not change. See [specs/removable-drives.md](../specs/removable-drives.md).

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

## Hashes

The content hash of a file is BLAKE3 with a 256-bit result, as text: `blake3:` and 64 lower-case hex digits. `is_blake3_text()` checks this form.

- `Blake3` computes the hash of data that comes in parts: `update()`, then `text()` or `digest()`.
- `hash_file(path, options)` reads a file in parts of 1 MiB. A cancel flag in the options stops it with `ErrorCode::conflict`. A file that does not exist gives `ErrorCode::not_found`.

BLAKE3 uses SIMD code (SSE4.1, AVX2 and AVX-512 on x86, NEON on Arm) when the processor has it. On one core of a 2024 x86-64 CPU, it hashes about 5 GB/s from memory. A scan is thus limited by the disk or the network.

## Scan a storage

`scan_storage(store, storage, host, options)` walks the root of the mount of the host and compares the files with the replicas of the storage (spec section 8). Run it on the host that has the mount.

1. The mount must be enabled, and its root must have the marker of the storage. Otherwise the scan gives `ErrorCode::io` and changes nothing.
2. The walk skips names that start with `.deckcast` (the marker) and does not follow links to folders. An error in the walk stops the scan before it changes anything.
3. The scan decides the changes with no transaction open, because hashes can take a long time.
4. When replicas must become missing, the scan reads the marker again. A mount that went offline during the walk thus does not make replicas missing.
5. The scan writes the changes in transactions of `batch_rows` changes (1000 by default), so that other programs can write between them.

| Found | Result |
| --- | --- |
| Same size and time | No change. A `missing` replica becomes `present`. |
| Different size or time | The replica becomes `changed`, with the new size and time. With `hash`, a file with a hash is read: the same hash makes the replica `present`, a different hash makes it `corrupt`. With `hash`, a `changed` or `corrupt` replica is also read again. |
| No file for a `present`, `changed` or `corrupt` replica | The replica becomes `missing`. |
| A new file with the size and hash of a missing replica | The replica moves to the new path and becomes `present` (a rename). The scan reads only new files with the size of a missing replica. |
| A new file | With `register_new`, an asset (the kind and title come from the name), an `original` file and a `present` replica. Otherwise the path is in `new_files`. |
| A part file (`.deckcast-part`) older than `part_age_s` | The scan removes it, unless the storage is read-only or `remove_part_files` is false. |

The scan does not change `pending` and `copying` replicas, because a copier owns them. It does not look into the folder of a bundle.

The report counts each result, and `warnings` has the paths that Windows cannot open (see `portable_problems()`), the paths that are not valid relative paths, and the paths that differ only in case. The `progress` callback is called each 1000 files of the walk (with a total of 0) and after each batch of changes. When it gives false, the scan stops and `cancelled` is true. A stop in the walk changes nothing.

The scan keeps the Unicode form of the names as the file system gives them (open point 1 of the specification). A copy keeps the form of its source.

`kind_of_path(rel_path)` gives the asset kind and the MIME type of the extension, for example `audio` and `audio/flac` for `.flac`. An unknown extension gives `other` and `application/octet-stream`.

## Check the hashes

`verify_storage(store, storage, host, options)` reads each `present`, `changed` and `corrupt` replica of the storage and compares its hash with the hash of its file. It skips bundles, `pending` and `copying` replicas, and replicas that were verified at or after `older_than_ms`.

| Result | State |
| --- | --- |
| The same hash | `present`, with the new size, time and `verified_ms` |
| A different hash | `corrupt` |
| No file | `missing` |
| The file has no hash | With `fill_missing_hash` (the default), the file gets the hash, and the replica becomes `present`. |

Each replica is written in its own transaction, after its hash. `verify_replica(store, replica, host)` checks one replica and gives its new state. A bundle gives `ErrorCode::unsupported` until phase A3.

## Copies and caches

A copy has two steps: a plan, then the copier. A playout engine plans the files of its rundown window for its cache, so that the rundown plays from the cache when the NAS fails.

### Plan

`plan_copies(store, target, files, options)` gives a `CopyPlan` (spec 7.1):

| List | Contents |
| --- | --- |
| `jobs` | One `CopyJob` for each file that has no present replica on the target: a `pending` replica, its path, the size and the bundle flag. A replica on the target in a different state (for example `missing` or `corrupt`) becomes `pending` again. |
| `present` | Files that already have a present replica on the target. |
| `no_source` | Files with no present or changed replica on a different storage. |

The plan is written in one transaction. A read-only target gives `ErrorCode::invalid_argument`. With `pin_until_ms`, the plan pins each replica on the target, also the present ones.

The path of a new replica comes from `options.path`:

| `CopyPath` | Path |
| --- | --- |
| `automatic` (default) | `asset` for a cache storage, else `source`. |
| `source` | The relative path of the best source (the order of `sources()`). When a different file has that path on the target, the asset form. |
| `asset` | `<asset uuid>/<role>`, then `-<name>` for a named file, then the extension of the source. A bundle has no extension. These paths are unique without case and without extension, as CasparCG needs (spec 7.5). |

### Copier

`run_copy(store, replica, host, options)` copies a file to its pending (or `copying`) replica on the host (spec 7.2):

1. The target mount must be online with the correct marker, and the target must not be read-only.
2. The sources are the readable replicas of the file that the host can read, in the resolve order (`AssetStore::resolve_all()`), without the target.
3. On a cache storage, the copier calls `make_room()` first. When the cache has no room, the copy gives `ErrorCode::conflict`. On a different storage, the disk must have the free space.
4. The replica becomes `copying`. The copier writes `<rel_path>.deckcast-part`, and computes the BLAKE3 hash while it copies.
5. When the file has a hash and the copy has a different hash, the copier removes the part, sets the source `corrupt`, and tries the next source. A read or write error also tries the next source, and adds a warning.
6. The copier sets the time of the source on the part, and renames the part to the final name. The replica becomes `present`, with `verified_ms` and `last_used_ms` set. A file that had no hash gets the hash of the copy.
7. When no source succeeds, or the copy stops, the part goes and the replica is `pending` again. A stop (the cancel flag, or a progress callback that gives false) gives `ErrorCode::conflict`.

`run_copies(store, jobs, host, options)` runs the jobs of a plan in order. A failed job does not stop the others. The report counts the copies, the failures, the bytes and the removed cache replicas.

### Bundles

A bundle is a file that is a folder, for example an HTML graphics template. The copier copies the folder to `<rel_path>.deckcast-part/` and renames the folder.

The hash of a bundle is the BLAKE3 hash of its manifest. `bundle_manifest(folder)` gives the manifest: one line for each regular file below the folder, sorted by relative path (byte order). Each line is the relative path, a tab, the size in decimal, a tab, the content hash of the file, and a line feed. Names that start with `.deckcast` are not in the manifest. `bundle_hash(folder)` gives the hash. `verify_replica()` and `verify_storage()` check bundles with this hash.

### Cache policy

`make_room(store, storage, host, bytes, policy)` removes replicas of a cache storage until it has room for the bytes (spec 7.4):

- The replicas of the storage (`present`, `copying`, `changed` and `corrupt`) plus the bytes must be at most `quota_bytes`, when the quota is not 0.
- The free space of the disk minus the bytes must be at least `min_free_fraction` of the disk (5 % by default), or `min_free_bytes` when that is more.

It never removes a pinned replica, or a `present` or `changed` replica when the file has no other `present` replica. It removes `corrupt` replicas first, then the replica with the oldest `last_used_ms`. Each replica row is removed (with a change in the change log) before its file is deleted, so that no host resolves a file that is about to go. When it cannot make the room, `enough` is false.

## Object storages

A storage of kind `object` is one bucket and one key prefix in a service with the S3 API (spec section 16): AWS S3, MinIO, Ceph, a NAS with an S3 service, or another provider. The client is in [object.md](object.md). The functions are in `deckcast/assets/object.hpp`; the build has them when it has `dc_object` (`DC_ASSETS_WITH_OBJECT` is 1).

### Set up

```cpp
dc::assets::Storage s;
s.name = "Off-site media";
s.kind = dc::assets::StorageKind::object;
s.purposes = dc::assets::purpose_archive;
s.priority = dc::assets::object_storage_priority;  // 500: a host uses a disk replica first.
const auto storage = store->add_storage(s).value();

dc::assets::ObjectStore location;
location.storage = storage;
location.endpoint = "https://nas.local:9000";  // Any S3 service.
location.bucket = "deckcast";
location.prefix = "media/";
(void)store->set_object_store(location);

// The root of the mount is the credential profile of the host (object.md, Credentials).
(void)store->set_mount({host, storage, "media"});

auto http = dc::net::make_curl_client({"DeckCast-Keep/1.0", {}, 5, 16U << 20U});
dc::assets::ObjectAccess access(*store, *http, host);
(void)dc::assets::prepare_object_root(*store, access, storage);  // Writes the marker object.
(void)dc::assets::check_object_mounts(*store, access);          // The mount becomes online.
```

`AssetStore::set_object_store()` keeps the location in the table `asset_object_store`: the endpoint, the region, the bucket, the key prefix (empty, or ends with `/`), the URL style, the storage class, the server-side encryption, and the two settings for services without checksum headers or conditional writes. The database holds no key. `ObjectAccess` makes one S3 client for each object storage that the host mounts, with the keys of the profile in the root of the mount. `ObjectAccessOptions::credentials` can give the keys from another place.

### Mounts

`AssetStore::check_mounts()` does not check the mounts of object storages. `check_object_mounts()` reads the marker object (`<prefix>.deckcast-storage.json`) of each one and writes the states with `AssetStore::record_mount_checks()`. A service that does not answer, keys that the service refuses, a missing profile and a missing marker give `offline`. The marker of another storage gives `mismatch`. `prepare_object_root()` writes the marker only when no object has its key.

### Resolve

A replica on an object storage has no path, so `resolve()`, `resolve_many()` and `resolve_all()` do not use it. `sources()` gives the replicas of object storages after the others. A host that needs a file that is only in object storage copies it to a disk first. `presign_replica()` gives a read URL of 15 minutes, for a redirect of Keep.

### Copies

Plan the copies with `plan_copies()`, as for disks, then run them with `run_object_copy()` or `run_object_copies()`. These functions call `run_copy()` for a copy between disks.

- **To an object storage.** The copier reads a disk replica that the host can read. A file of at most one part (64 MiB) is one PUT. A larger file is a multipart upload with parts of 64 MiB (`ObjectAccessOptions::part_bytes`). A stopped upload continues: the copier finds the upload of the key, and sends only the parts that the service does not have. The object gets the BLAKE3 hash in `x-amz-meta-deckcast-blake3`. The copier compares the hash of what it read before the upload completes. A different hash makes the source `corrupt`, and the copier stops the upload. A large file with no hash is hashed first, because the metadata goes with the start of the upload. The replica gets the size and the `Last-Modified` time of the object.
- **From an object storage.** When the host can read no disk replica, the copier reads the object in ranges of 8 MiB into the part file. A part file of a stopped copy is kept and continued. The copier checks the hash, renames the part, and sets the time of the file to the time of the object. A cache target uses the cache policy, as `run_copy()` does.
- A bundle, and a copy between two object storages, give `unsupported` in this version.

`clean_object_uploads()` stops the multipart uploads below the prefix that started before a time. Run it each day with a time 24 hours ago (spec 16.5). On MinIO and other services that list uploads only by the full key, the list is empty. These services remove the old uploads themselves.

### Scan

`scan_object_storage()` lists the keys below the prefix, 1000 for each request, and compares the size and the `Last-Modified` time with the replicas. A different size or time makes the replica `changed`, or, with `ScanOptions::hash`, `present` or `corrupt` after a read of the object. A new object becomes an asset with `register_new`; its hash comes from its metadata, or from a read with `hash`. A replica whose key is not in the list becomes `missing`, but only after a complete list and a second read of the marker. Names that start with `.deckcast` are skipped. The scan does not find moves.

## Storage files

`storage_files.hpp` reads and writes files on a storage that are not assets, for example the database archives and settings files of a backup. The same functions work on a disk storage and on an object storage. For an object storage, give the `ObjectAccess` of the host.

- `put_storage_file(store, host, storage, rel_path, source)` writes a local file. On a disk storage, the copy goes to a part file and is then renamed. On an object storage, it is one PUT or a multipart upload, with the BLAKE3 hash in the metadata. A file that exists is replaced. A read-only storage gives invalid_argument.
- `get_storage_file(store, host, storage, rel_path, destination)` reads a file to a local file, through a part file. On an object storage, the hash of the data must be the hash in the metadata.
- `list_storage_files(store, host, storage, folder)` lists the files below a folder, in the order of their relative paths. It does not give the marker, the other files of DeckCast or the part files.
- `remove_storage_file(store, host, storage, rel_path)` removes a file. A file that does not exist is not an error.
- `stat_storage_file(store, host, storage, rel_path)` gives the size and the time of a file, or no value when it does not exist.
- `read_storage_range(store, host, storage, rel_path, offset, length)` reads a range of a file. On an object storage it is one ranged GET.

These files have no rows in the asset tables.

## Volumes

A volume is one name for content on more than one storage, its members (spec section 18). The store keeps the volumes:

- `add_volume()`, `update_volume()`, `remove_volume()`, `find_volume()`, `find_volume_by_name()` and `volumes()`. A volume with members cannot be removed. `min_copies` 0 means that each member must have each file (a mirror).
- `set_volume_member(storage, volume)` adds a storage to a volume, or removes it with no value. A storage is a member of at most one volume. A cache cannot be a member. `volume_of()` and `volume_members()` read the members. Call `prepare_root()` (or `prepare_object_root()`) again after a change: the marker of a member has format 2 and the UUID of its volume.
- `set_volume_prefix(volume, channel, prefix)` sets the prefix of a channel. The empty channel is the shared prefix. A prefix that is below or above the prefix of a different channel gives `conflict`. A change of a prefix does not move files. `channel_of(volume, rel_path)` and `prefix_of(volume, channel)` read them.

`ResolveOptions::volume` limits `resolve()`, `resolve_all()` and `resolve_many()` to the members of one volume.

`check_volume(store, volume)` counts the present replicas of each file on the members:

| Health | Condition |
| --- | --- |
| `complete` | Each file has the copies that it needs. |
| `degraded` | A file has fewer copies but at least one, or its only copies are on members that are offline on all hosts (`unknown`). |
| `at_risk` | A file has no present copy, and a missing, changed or corrupt one. |

The report also counts the files that are below no channel prefix.

`plan_volume_sync(store, volume, host)` makes the copy jobs that bring each file to its copies. The targets are the members that the host mounts, online and writable, that have no present or planned replica of the file. Disk members come first, the one with the most free space first. Object members come after them. The jobs keep the relative path of the source. Run them with `run_copies()`, or with `run_object_copies()` for an object target.

## Keep: uploads and downloads

DeckCast Keep (spec section 11) uses these functions. Keep has its own HTTP server and API. Core does not define the URLs.

### Uploads

`ingest_file(store, host, storage, source, request)` adds a local file as a new asset on an ingest storage:

1. It checks the storage (purpose `ingest`, not read-only) and the relative path. A path that a replica or a file has already gives `conflict`.
2. It computes the BLAKE3 hash of the source. When `IngestRequest::expected_hash` is set, it must be the same, else `parse`.
3. It writes the file with `put_storage_file()`: through a part file on a disk, or as an upload on an object storage.
4. In one transaction, it adds the asset, the original file and a present, verified replica. The kind, the MIME type and the title come from the request, or from the path as a scan does.

When step 4 fails, it removes the file again.

### Downloads on Keep

1. `find_content(store, file, host, object)` finds a present replica that Keep can read: first a disk replica in the order of `resolve_all()`, then a replica on an object storage that the host mounts. A bundle gives `unsupported`. Keep can also redirect to `presign_replica()` for an object replica.
2. `parse_range_header(header, size)` reads one range of the `Range` header. No value: send the whole file (200). `invalid_argument`: send the whole file. `conflict`: answer 416.
3. `read_storage_range()` reads the bytes. `content_range_value()` gives the `Content-Range` header.
4. `digest_header_value(hash)` gives the `Digest` header: `blake3=<Base64 of the 32 bytes>`.

### Copies from Keep

A host that cannot mount the storages of a file gets it from Keep. `run_remote_copy(store, replica, host, http, source)` copies the file to a pending replica on a storage of the host, for example a cache:

1. On a cache, `make_room()` makes room with the cache policy.
2. It requests the URL in ranges of 8 MiB (`RemoteSource::range_bytes`) with the `Range` header, and appends each range to the part file. A part file of a stopped copy is continued. A server that sends the whole file (200) is also accepted.
3. When the response has a `Digest` header with a BLAKE3 hash, it must be the hash of the file, else `parse`. The hash of the data must also be the hash of the file.
4. It renames the part file, and sets the replica present and verified. A file with no size or no hash gets them from the copy.

On failure the replica is pending again. HTTP 404 gives `not_found`, and other errors give `io`. `RemoteSource::headers` holds the authorization of the host.

## Tracks of the music library

The table `track_asset` links a track of `dc_library` to an asset. A track has at most one asset.

- `link_track(track, asset)` adds or replaces the link of a track. `unlink_track(track)` removes it.
- `track_asset(track)` gives the asset of a track. `asset_tracks(asset)` gives the tracks of an asset.
- When an asset is removed, its links go too.

`adopt_tracks(store, host, options)` links the tracks of the library (spec section 9). It needs the table `track` of `dc_library` in the database of the store. `dc_assets` does not link `dc_library`: it reads only the columns `id`, `path`, `title` and `length_ms`.

1. It checks the mounts of the host. Only online mounts are used. When a root is below a different root, the deeper root is used.
2. It removes the links of tracks that are no longer in the library.
3. For each track with no link whose path is below an online root:
   - When a replica is at the path, the track gets the asset of that replica (for example from a scan with `register_new`).
   - Otherwise it makes an asset with the title of the track, an `original` file with the length of the track, and a `present` replica. With `hash`, it reads the file for its hash.
4. A track whose file does not exist gives a warning and stays without a link. A track below no online root counts as `outside`.

Run it again after a scan or an import: tracks that have a link are not changed. A program that has the asset of a track resolves the file for its own host, and uses `track.path` only when the track has no asset.

## Shared database

The module is `assets`. Each change records a row in the change log, in the same transaction:

| Entity | Entity ID | Changes |
| --- | --- | --- |
| `host` | host | `insert` and `update` of `register_host()`, `remove` |
| `storage` | storage | `insert`, `update`, `remove` |
| `mount` | host | All changes of the mounts of the host, and a change of a state in `check_mounts()` |
| `asset` | asset | `insert`, `update`, `remove`. A change of a file is an `update` of its asset. |
| `replica` | replica | `insert`, `update` (state or path), `remove` |
| `track_asset` | track | `update` of `link_track()`, `remove` of `unlink_track()` |
| `object_store` | storage | `update` of `set_object_store()` |

## Schema

All back ends have the same tables and columns: `asset_host`, `asset_storage`, `asset_mount`, `asset`, `asset_file`, `asset_replica` (from version 2) `track_asset`, (from version 3) `asset_object_store`, and (from version 4) `asset_volume`, `asset_volume_member` and `asset_volume_prefix`. The schemas are in `libs/assets/src/schema.cpp`. The foreign keys cascade only from `asset` to `asset_file` to `asset_replica`, because SQL Server refuses two cascade paths to one table. The store removes the mounts of a host or storage first. `track_asset` cascades from `asset`. Its `track_id` has no foreign key, because the table `track` is in a different module and can be absent.

`assets_schema(backend)` gives the schema of these tables for `db::import_archive()` and `db::test_restore()`.

Relative paths, UUIDs and file names use a binary collation on MySQL and SQL Server, so that case counts on all back ends.

## Benchmarks

`dc_assets_bench` measures `resolve()` of one file in 100,000 files with three storages, `resolve_many()` of 500 files, `find_assets()` with two words and a page of 100 in 100,000 assets, `add_asset()` with a file and a replica for 1000 assets in one transaction, `normalize_rel_path()`, the BLAKE3 hash of 1 MiB, and a scan with no hashes of 2000 files that did not change. On a 2024 x86-64 CPU with SQLite in memory, `resolve()` takes about 3 µs, and the scan handles about 50,000 files each second: 100,000 files take about 2 s.

## Tests

The store, resolve and scan tests run on each back end: SQLite in memory, and each server that a `DC_TEST_*` variable names (see [db.md](db.md#test-servers)). The tests have the ctest resource lock `database_servers`. The copy tests run on each back end, and cover the paths of a plan, a corrupt source, a stop, the cache quota and bundles. The object storage tests (`object_test.cpp`) run on each back end against an S3 service in memory (`fake_s3.hpp`): the location, the mount states, an upload and a download, a corrupt source and object, a stopped download, a multipart upload that continues after a stop, the scan, the clean-up of uploads, the storage files, and an upload to an object ingest storage with its ranges. The ingest tests (`ingest_test.cpp`) cover the rows of an upload and the requests that it refuses. The content tests (`content_test.cpp`) cover the forms of the `Range` and `Digest` headers, `find_content()` and the reads of ranges. The volume tests (`volume_test.cpp`) cover the volumes and members, the channel prefixes, the markers, resolve in a volume, the check and the sync of a mirror, and a member that is offline. The remote copy tests (`remote_test.cpp`) use a Keep server in memory: copies in ranges, a copy that continues after a failure, a server that sends the whole file, a file with no size or hash, and the failures. The adoption tests use a SQLite file that the store and the library share. They make their tracks with `dc_library` when the build has it, and otherwise with a table that has the columns that `adopt_tracks()` reads. The hash tests use the official BLAKE3 test vectors.

## Not in this version

The Keep server itself (phase A4) is in the Keep repository. The backups (phase A6) are in `dc_backup` (see [backup.md](backup.md)). Bundles on object storages, copies between two object storages, and the keys of the role of a cloud computer come later. See section 13 of the specification.

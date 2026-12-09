# Asset storage specification

Status: draft. Phase A1 is implemented in `dc_assets`. Phases A2 to A4 are planned.

This document specifies how DeckCast keeps audio, video and other asset files on more than one storage location, and how each computer finds a copy that it can read. A storage location can be a disk in a playout server, a network share on a NAS, a removable drive, or a cache folder of a playout engine. The library `dc_assets` implements this specification. [modules/assets.md](../modules/assets.md) is the reference of its API.

## 1 Scope

### 1.1 Problems to solve

1. The library keeps the absolute path of each file (`track.path`). This path is correct only on the computer that scanned the file. A playout engine on a different computer cannot use it.
2. A station has more than one computer: a station server, playout engines, studio clients and ingest computers. Each computer mounts the NAS at a different path, for example `\\nas\media` on Windows and `/mnt/media` on Linux.
3. A playout engine must stay on air when the NAS or the network fails. Thus the engine needs a local copy of the files of its rundown.
4. A NAS that is not mounted looks like an empty folder. A program must not then mark all its files as missing.
5. TV needs more than one file for each asset: the original, a house-format conversion for CasparCG, and a small proxy for preview in the web front end.
6. Assets are not only audio: video clips, images (logos, cover art), HTML graphics templates, captions and documents.

Section 15 shows the three deployments: local, hybrid and fully networked.

### 1.2 Goals

1. Store each file location as a storage and a path relative to the root of that storage.
2. Let each computer (host) have its own root path for each storage that it can reach (a mount).
3. Give a storage an identity that the program can check, so that a wrong or missing mount is found.
4. Let one asset have many files (roles), and let each file have many copies (replicas) on different storages.
5. Find the best readable copy of a file for a host quickly.
6. Copy files to the cache of a playout engine before the rundown needs them, and verify each copy.
7. Find new, changed, moved and missing files with a scan.
8. Work on all `dc_db` back ends, in the shared database, with the change log.

### 1.3 Non-goals

1. Object storage (S3 and compatible). The data model keeps a storage kind for it. A later phase can add it.
2. A distributed file system. DeckCast does not replace the replication of the NAS.
3. Media conversion. `dc_media` converts files. `dc_assets` only records the result as a file of the asset.
4. Rights management and metadata of the content. The library and the station server keep these.

## 2 Terms

| Term | Meaning |
| --- | --- |
| Host | A computer that reads or writes assets: a station server, a playout engine, a studio client or an ingest computer. |
| Storage | A place that holds asset files, with one root folder. Examples: a share on a NAS, a folder on the disk of a playout server, the cache of an engine. |
| Mount | How one host reaches one storage: the root path of the storage on that host. |
| Marker | The file `.deckcast-storage.json` in the root of a storage. It holds the storage UUID. |
| Asset | One item of content, for example a song, a video clip, a logo or a graphics template. |
| File | One rendition of an asset, with a role: original, house, proxy, thumbnail, waveform or sidecar. |
| Replica | One copy of a file on one storage, at one relative path. |
| Relative path | The path of a replica below the root of its storage. It uses "/" separators and UTF-8. |
| Resolve | Find the absolute path of a readable replica of a file, for one host. |

## 3 Data model

```
host 1───* mount *───1 storage 1───* replica *───1 file *───1 asset
```

### 3.1 Host

| Field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `uuid` | text | The host identity. It is unique. See 3.6. |
| `name` | text | A name for people, for example "Engine 1". |
| `role` | text | Free text, for example `server`, `engine`, `studio` or `ingest`. |
| `last_seen_ms` | integer | When the host last checked its mounts, in ms since 1970 (UTC). |

### 3.2 Storage

| Field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `uuid` | text | The storage identity. It is unique. The marker holds the same UUID. |
| `name` | text | A name for people, for example "NAS media". |
| `kind` | integer | `local` (a disk in one host), `network` (a share that many hosts can mount), `removable` or `object` (reserved). |
| `purposes` | integer | A set of flags: `library`, `ingest`, `cache`, `archive`, `proxy`. |
| `priority` | integer | A lower number is a better source. The default is 100. |
| `read_only` | 0 or 1 | When 1, no program writes to the storage. |
| `owner_host_id` | integer or NULL | The host that holds a `local` storage. NULL for a `network` storage. When the host is removed, the value becomes NULL. |
| `quota_bytes` | integer | The maximum size of the files of a `cache` storage. 0 is no limit. |

A storage that has replicas cannot be removed. Remove or move its replicas first.

### 3.3 Mount

| Field | Type | Rule |
| --- | --- | --- |
| `host_id`, `storage_id` | integer | The key. A host has at most one mount for each storage. |
| `root` | text | The root folder on that host, in UTF-8, in the form of its operating system: `/mnt/media`, `D:\Media` or `\\nas\media`. |
| `enabled` | 0 or 1 | When 0, the host does not use the mount. |
| `state` | integer | `unknown`, `online`, `offline` (no marker) or `mismatch` (a marker with a different UUID). |
| `checked_ms` | integer | When the host last checked the mount. |

### 3.4 Asset and file

| Asset field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `uuid` | text | A stable identity. A cache file name can use it. |
| `kind` | integer | `audio`, `video`, `image`, `graphics`, `document`, `data` or `other`. |
| `title` | text | A name for people. |
| `state` | integer | `active`, `archived` or `deleted`. |
| `created_ms`, `updated_ms` | integer | Times in ms since 1970 (UTC). |

| File field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `asset_id` | integer | The asset. Remove the asset, and its files and replicas go too. |
| `role` | integer | `original`, `house`, `proxy`, `thumbnail`, `waveform` or `sidecar`. |
| `name` | text | Empty, or a name that makes a sidecar unique, for example `captions.en`. (`asset_id`, `role`, `name`) is unique. |
| `media_type` | text | The MIME type, for example `audio/flac` or `video/mp4`. |
| `size` | integer | The size in bytes. |
| `content_hash` | text | Empty, or `<algorithm>:<hex>`, for example `blake3:9a3f...`. |
| `duration_ms` | integer | The length of audio or video, or 0. |
| `is_bundle` | 0 or 1 | When 1, the file is a folder (for example an HTML graphics template). See 7.3. |

### 3.5 Replica

| Field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `file_id` | integer | The file. |
| `storage_id` | integer | The storage. (`storage_id`, `rel_path`) is unique. A file has at most one replica on a storage. |
| `rel_path` | text | The relative path. See 4. |
| `size`, `mtime` | integer | The size and modification time (seconds since 1970) that the last scan or copy found. |
| `state` | integer | `present`, `missing`, `pending` (a copy is planned), `copying`, `changed` (size or time differ from the file) or `corrupt` (the hash differs). |
| `verified_ms` | integer | When a program last compared the hash, or 0. |
| `last_used_ms` | integer | When an engine last played the replica. Only `cache` storages use it. |
| `pinned_until_ms` | integer | A cache must keep the replica until this time. 0 is not pinned. |

### 3.6 Host identity

Each host has one UUID. `dc_assets` finds it in this order:

1. The environment variable `DECKCAST_HOST_ID`.
2. The file `host.json` in the settings folder for all users (`system_settings_folder()`).
3. The file `host.json` in the data folder of the user (`user_data_folder()`). When no file exists, `dc_assets` makes a new UUID and writes it here.

`host.json` is JSON: `{"format": 1, "id": "<uuid>", "name": "<name>"}`. A service that runs as a system account uses the file for all users. A copy of a disk image must get a new `host.json`, because two hosts with one UUID share their mounts.

## 4 Relative paths

A relative path obeys these rules. A path that breaks a rule gives `invalid_argument`.

1. It is not empty. It is UTF-8.
2. It uses "/" as the separator. The normal form changes "\" to "/".
3. It does not start with "/", and it has no drive letter (`C:`) or URL scheme.
4. It has no empty name, no "." name and no ".." name. The normal form removes "." names and double separators.
5. It has no control characters (0x00 to 0x1F).
6. It has at most 400 characters in total and at most 255 bytes in each name. The index keys of the database servers set this limit.

The store keeps the case and the Unicode form of the path as the scan reads them. The match is exact. A storage on a file system that ignores case can thus have two rows for one file when two programs write different case. The scan reports this as a warning.

A path that Windows cannot open is *not portable*. `portable_problems()` finds: the characters `< > : " | ? *`, a name that ends with a space or ".", and the device names `CON`, `PRN`, `AUX`, `NUL`, `COM1` to `COM9` and `LPT1` to `LPT9` (also with an extension). The scan and the copy report these paths as warnings. They do not stop.

## 5 Storage marker and mount checks

### 5.1 The marker

The marker is the file `.deckcast-storage.json` in the root of a storage:

```json
{"format": 1, "storage": "6f1c...-...", "name": "NAS media", "created_ms": 1796000000000}
```

1. `create_storage()` with a root writes the marker. A root that has a marker with a different UUID gives `conflict`.
2. A program never writes asset files to a root that has no correct marker.
3. A scan ignores the marker and all names that start with `.deckcast`.

### 5.2 Mount check

`check_mounts(host)` checks each enabled mount of the host:

| Result | Condition | State |
| --- | --- | --- |
| Online | The marker exists and has the UUID of the storage. | `online` |
| Offline | The root or the marker does not exist, or cannot be read. | `offline` |
| Mismatch | The marker has a different UUID. | `mismatch` |

The check writes the state and `checked_ms` of each mount, and `last_seen_ms` of the host. A program checks the mounts when it starts and then each 60 s (the program sets the interval). Only an `online` mount is a source for resolve, scan or copy.

Rule: a scan of an `offline` or `mismatch` mount does not mark replicas as missing. This rule prevents the error of problem 4 in 1.1.

## 6 Resolve

`resolve(file, host)` gives the absolute path of the best replica that the host can read. It uses these replicas only:

1. The state of the replica is `present` or `changed`.
2. The host has an enabled mount of the storage, and the state of the mount is `online` (or `unknown` when the caller permits it).

It orders the replicas by:

1. A `local` or `removable` storage that the host owns (`owner_host_id`) comes first.
2. A `cache` storage comes before others of the same locality.
3. Then the lower `priority`.
4. Then the lower storage ID.

The path is the mount root joined with the relative path. With `Verify::exists`, resolve also checks that the file exists, and tries the next replica when it does not. When no replica is readable, resolve gives `not_found`, and `sources()` gives the storages that hold a copy. The caller can then plan a copy (section 7).

`resolve_many()` resolves a list of files in one query. A playout engine resolves the items of its rundown with it.

Resolve is a hot path: the radio engine resolves each item and the Auto DJ resolves many candidates. `dc_assets_bench` measures it.

## 7 Copies and caches

Phase A3 implements this section.

### 7.1 Copy plan

`plan_copies(host, target storage, files, pin_until)` makes a list of copy jobs: one for each file that has no `present` replica on the target. For each job, it adds a `pending` replica and picks a source with the resolve order of the host. A playout engine runs the plan for the files of its rundown window (24 hours by default), so that the rundown plays from the local cache when the NAS fails.

### 7.2 Copy

1. The copier writes to `<rel_path>.deckcast-part` and sets the replica to `copying`.
2. It computes the hash while it copies. When the file has a hash and the new hash is different, the copy fails and the copier removes the part file. The source replica becomes `corrupt`, and the copier tries the next source.
3. It sets the modification time of the copy to that of the source, renames the part file to the final name, and sets the replica to `present` with `verified_ms`.
4. A copy that stops (crash, power loss) leaves a part file. The next scan of the storage removes part files that are older than one hour.

### 7.3 Bundles

A bundle is a file that is a folder, for example an HTML graphics template for CasparCG with its scripts and images. The hash of a bundle is the hash of a manifest: the sorted list of the relative paths, sizes and hashes of its files. A copy of a bundle copies the folder to `<rel_path>.deckcast-part/` and renames the folder.

### 7.4 Cache policy

A `cache` storage has a `quota_bytes` and a minimum free space (the default is 5 % of the disk). When a copy needs more room, the copier removes replicas in this order:

1. Never a replica with `pinned_until_ms` in the future.
2. Never the only `present` replica of a file.
3. The replica with the oldest `last_used_ms` first.

A removed replica row is removed from the database in the same transaction as the decision, before the file is deleted. Thus no host resolves a file that is about to go.

### 7.5 TV engine and CasparCG

CasparCG plays clips from its media folder, and AMCP names a clip by its path below that folder, without the extension, in upper case. The TV engine thus uses a `cache` storage whose root is the CasparCG media folder, mounted on the CasparCG host. The engine copies the `house` file of each asset of the rundown into it, and gives CasparCG the relative path of the replica without the extension. The relative paths of a TV cache must be unique without case and without extension: the copy plan uses `<asset uuid>/<role>` as the path for this reason.

## 8 Scan and reconcile

Phase A2 implements this section.

`scan_storage(storage, host, options)` walks the root of an `online` mount and compares the files with the replicas of the storage:

| Found | Action |
| --- | --- |
| A file with a replica, same size and time | No change. |
| A file with a replica, different size or time | The replica becomes `changed`. With `options.hash`, the scan computes the hash: when it is the same as the file hash, the replica becomes `present` again. |
| A replica with no file | The replica becomes `missing`. Not on an offline mount (5.2). |
| A file with no replica | With `options.register`, the scan makes an asset, an `original` file and a replica. The kind comes from the extension. Otherwise the report lists the file. |
| A missing replica and a new file with the same size and hash | The scan moves the replica to the new path (a rename). |
| A part file older than one hour | The scan removes it, unless the storage is read-only. |

The scan runs in batches of 1000 rows in one transaction each, so that other programs can write between batches. It records one change for each replica that changes state. A scan of 100,000 files without hashes must take less than 10 s on a local SSD; `dc_assets_bench` measures the compare step.

### 8.1 Hash

The hash algorithm is BLAKE3 (public domain or Apache-2.0), with a 256-bit result, written `blake3:<64 hex digits>`. It is fast (more than 1 GB/s on one core with SIMD) and it is a cryptographic hash, so that files that users upload cannot make a false match. The `content_hash` text keeps the algorithm name, so that a later version can add an algorithm.

## 9 The music library

The library keeps `track.path` as before. A program that does not use `dc_assets` works as before.

Phase A2 adds the link table `track_asset` (`track_id` unique, `asset_id`) in the module `assets`, and `adopt_tracks(library, store, host)`. For each track whose path is below the root of an online mount of the host, adopt makes an asset (kind `audio`), an `original` file and a replica with the relative path. A program that has the asset of a track then resolves the file for its own host, and uses `track.path` only when it has no asset.

The importers of `dc_exchange` keep their path prefix maps. A path prefix map can then become a mount of the host of the other program.

## 10 Shared database and change log

`dc_assets` is the module `assets` of the database. Its changes go to the change log with the module `assets` and these entities:

| Entity | Changes |
| --- | --- |
| `host` | insert, update (not for `last_seen_ms` alone), remove |
| `storage` | insert, update, remove |
| `mount` | insert, update (also a change of `state`), remove. The entity ID is the host ID: read all the mounts of the host again. |
| `asset` | insert, update, remove. A change of a file of the asset is an update of the asset. |
| `replica` | insert, a change of `state` or `rel_path`, remove. Not for `last_used_ms` or `pinned_until_ms`, which change often. |

## 11 DeckCast Keep: the asset server

DeckCast Keep (repository `deckcast/keep`) is the asset server and its management client. Keep uses `dc_assets`. It runs on a NAS, on the station server or on its own computer.

Keep does these tasks:

1. **Queries.** It gives assets, files, replicas, storages and mounts over an HTTPS API, with search and paging.
2. **Downloads.** It sends the content of a file. A host that cannot mount a storage (for example an engine in a different building) gets its files here. Keep resolves the file for its own host and sends it, with HTTP range requests and the hash in the `Digest` header. The host writes the file to its cache with the copy steps of 7.2.
3. **Uploads.** It receives new files, writes them to an `ingest` storage with the copy steps of 7.2, and makes the asset, the `original` file and the replica.
4. **Cataloguing.** It scans storages (section 8), registers new files, and runs the copy plans of the engines (section 7).

The management client shows the storages, mounts and their states, the assets and their replicas, and the copy jobs.

Phase A4 builds Keep. It needs an HTTP server. The repository `deckcast/keep` has its own design document for the API, the client and the deployment.

## 12 Errors

| Code | Cause |
| --- | --- |
| `invalid_argument` | A relative path, a UUID, a name or an enum value is not correct. |
| `not_found` | The host, storage, asset, file, replica or mount does not exist, or no replica is readable. |
| `conflict` | A unique key (a second replica of a file on a storage, a path that a replica already has, a second file with the same role and name), a marker with a different UUID, or the removal of a storage that has replicas. |
| `io` | A marker or `host.json` cannot be read or written. |
| `unsupported` | The database has a newer `assets` schema. |

## 13 Phases

| Phase | Contents | Needs |
| --- | --- | --- |
| A1 | Schema on all back ends, hosts, host identity, storages, markers, mounts, mount checks, assets, files, replicas, relative paths, resolve, change log, benchmarks | `dc_db` |
| A2 | Scan and reconcile, BLAKE3 hashes, verify, `track_asset` and `adopt_tracks()` | A1, `dc_library` |
| A3 | Copy plans, the copier, bundles, cache policy | A2 |
| A4 | DeckCast Keep: the asset server and its management client (queries, downloads, uploads, cataloguing) | A3, an HTTP server |

## 14 Open points

1. Unicode form: macOS can give names in NFD and other systems in NFC. Phase A2 decides if the scan changes names to NFC.
2. Object storage (S3): a later phase. The `object` kind is reserved.
3. Copies between two NAS units (replication for backup): the NAS can do this. DeckCast can record the result with a scan of the second unit.

## 15 Deployments

The same data model serves three deployments. Only the hosts, storages and mounts change. In each diagram, a box with a path is a mount: the root of a storage on that host.

### 15.1 Local: one computer

One computer runs the programs, the database and the playout. This is the use of Air or Floor in a small studio or at one venue.

```mermaid
flowchart LR
    subgraph PC["Host: studio computer"]
        APP["Air or Floor<br/>(program and playout engine)"]
        DB[("SQLite<br/>deckcast.sqlite<br/>in the user data folder")]
        LIB[/"Storage: local music<br/>kind local, purpose library<br/>mount D:\Music"/]
    end
    APP -- "dc_db" --> DB
    APP -- "resolve: mount root + relative path" --> LIB
```

- One host, one `local` storage, one mount. `owner_host_id` is the computer.
- The storage has the purposes `library` and `cache` together, so no copy is necessary.
- When the music moves to a new disk, change the root of the mount only. The relative paths stay.

### 15.2 Hybrid: local playout, remote database and assets

The playout engine and the studio client run on the studio computer. The database and the asset files are on a server or a NAS in a different place. The engine keeps a local cache of its rundown, so that a failure of the network does not stop the output.

```mermaid
flowchart LR
    subgraph STUDIO["Host: studio computer"]
        CLIENT["Studio client<br/>(live assist)"]
        ENGINE["Radio engine"]
        CACHE[/"Storage: engine cache<br/>kind local, purpose cache<br/>quota 200 GB<br/>mount C:\DeckCast\cache"/]
        CLIENT --> ENGINE
        ENGINE -- "plays from" --> CACHE
    end
    subgraph REMOTE["Data centre or office"]
        DB[("PostgreSQL<br/>central database")]
        NAS[/"Storage: NAS media<br/>kind network, purpose library<br/>mount \\nas\media"/]
    end
    ENGINE -- "dc_db over TLS<br/>rundown, change log" --> DB
    CACHE -. "copy plan: the next 24 h<br/>copy and verify (BLAKE3)" .- NAS
```

- Two storages: the NAS (`network`, `library`) and the engine cache (`local`, `cache`, owned by the studio computer).
- Resolve on the studio computer gives the cache copy first (section 6). When the item is not in the cache yet and the NAS is online, it gives the NAS copy.
- When the NAS is not reachable over a file share, the engine gets the files from DeckCast Keep over HTTPS (section 11).
- When the network fails, the engine plays its local rundown from the cache. The mount check marks the NAS `offline`, and no scan marks the NAS files as missing (section 5.2).

### 15.3 Fully networked station

Many users, more than one kind of playout engine, one central database and more than one storage server. The station server is the only program that users connect to.

```mermaid
flowchart TB
    subgraph USERS["Users"]
        WEB["Web front end<br/>producers, traffic, admins"]
        STUDIO["Studio clients<br/>live assist"]
        REMOTEDJ["Remote presenters<br/>upload and stream in"]
        FLOOR["Floor at a venue<br/>DJ decks"]
    end

    subgraph CORE["Station core"]
        SERVER["Station server<br/>scheduler, API, ingest,<br/>copy planner"]
        DB[("Central database<br/>PostgreSQL, MariaDB,<br/>SQL Server or Firebird")]
        SERVER --- DB
    end

    subgraph STORAGE["Storage servers"]
        NAS1[/"NAS media<br/>network, library<br/>priority 10"/]
        NAS2[/"NAS archive<br/>network, archive<br/>read-only, priority 50"/]
        INGEST[/"Ingest drop folder<br/>network, ingest"/]
        PROXY[/"Proxy store<br/>network, proxy"/]
    end

    subgraph ENGINES["Playout engines"]
        subgraph R1["Host: radio engine 1"]
            RE1["Radio engine<br/>channel FM"]
            RC1[/"Cache<br/>local, cache"/]
        end
        subgraph R2["Host: radio engine 2"]
            RE2["Radio engine<br/>channel web stream"]
            RC2[/"Cache<br/>local, cache"/]
        end
        subgraph TV["Host: TV engine"]
            ROLL["DeckCast Roll<br/>(AMCP and OSC)"]
            CASPAR["CasparCG Server"]
            CMEDIA[/"CasparCG media folder<br/>local, cache<br/>house files"/]
            ROLL --> CASPAR
            CASPAR -- "plays clips from" --> CMEDIA
        end
    end

    WEB -- "HTTPS API" --> SERVER
    STUDIO -- "HTTPS API, WebSocket" --> SERVER
    STUDIO -- "live assist" --> RE1
    REMOTEDJ -- "upload" --> SERVER
    FLOOR -- "dc_db" --> DB
    FLOOR -- "mount" --> NAS1

    SERVER -- "rundown over WebSocket" --> RE1
    SERVER -- "rundown over WebSocket" --> RE2
    SERVER -- "rundown over WebSocket" --> ROLL

    SERVER -- "mounts" --> NAS1
    SERVER -- "mounts" --> NAS2
    SERVER -- "watches" --> INGEST
    SERVER -- "writes proxies" --> PROXY

    NAS1 -. "copy plan" .-> RC1
    NAS1 -. "copy plan" .-> RC2
    NAS1 -. "copy plan: house files" .-> CMEDIA
    NAS2 -. "restore" .-> NAS1
```

- Each host has its own UUID and its own mounts. The station server mounts all storage servers. Each engine mounts the NAS media share and its own cache. An engine in a different building has no NAS mount and gets its files from DeckCast Keep over HTTPS (section 11).
- The station server runs the copy planner for each engine: the files of the next 24 hours of the rundown go to the cache of the engine, and the cache pins them (section 7.4).
- The TV engine has the CasparCG media folder as its cache. It copies the `house` file of each video asset there, and gives CasparCG the relative path (section 7.5).
- The web front end shows the `proxy` files from the proxy store, so that browsers do not read the large originals.
- New uploads go to the ingest drop folder. The station server registers them, converts them with `dc_media`, and writes the `house` and `proxy` files.
- All programs see changes of storages, mounts, assets and replicas through the change log (section 10).

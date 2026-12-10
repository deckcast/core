# Asset storage specification

Status: draft. Phases A1 to A3 and A5 are implemented in `dc_assets` and `dc_object`. Of phase A6, the database archive (17.3) is implemented in `dc_db`, and the schedules, the retention, the encryption of archives, the asset backup, the plan and run tables, the runner and the restore (17.3 to 17.6) in `dc_backup`. Of phase A4, the parts in core are implemented in `dc_assets`: uploads to an ingest storage, the reads of ranges with the `Range` and `Digest` headers, and the copies from Keep over HTTP. The Keep program itself (its server, scheduler, UI and `keepctl restore-db`) is in the Keep repository. Phase A7 is implemented in `dc_assets`.

This document specifies how DeckCast keeps audio, video and other asset files on more than one storage location, and how each computer finds a copy that it can read. A storage location can be a disk in a playout server, a network share on a NAS, a removable drive, or a cache folder of a playout engine. The library `dc_assets` implements this specification. [modules/assets.md](../modules/assets.md) is the reference of its API.

## 1 Scope

### 1.1 Problems to solve

1. The library keeps the absolute path of each file (`track.path`). This path is correct only on the computer that scanned the file. A playout engine on a different computer cannot use it.
2. A station has more than one computer: a station server, playout engines, studio clients and ingest computers. Each computer mounts the NAS at a different path, for example `\\nas\media` on Windows and `/mnt/media` on Linux.
3. A playout engine must stay on air when the NAS or the network fails. Thus the engine needs a local copy of the files of its rundown.
4. A NAS that is not mounted looks like an empty folder. A program must not then mark all its files as missing.
5. TV needs more than one file for each asset: the original, a house-format conversion for CasparCG, and a small proxy for preview in the web front end.
6. Assets are not only audio: video clips, images (logos, cover art), HTML graphics templates, captions and documents.

7. A station must keep a copy of its database and its assets in a different place, for example in object storage (S3), so that it can recover after a fire, a theft or ransomware.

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
9. Keep replicas in S3 and S3-compatible object storage (section 16).
10. Back up the database and the assets on a schedule, to local storage or to S3 (section 17).

### 1.3 Non-goals

1. Playout from object storage. A playout engine plays only files on a disk. It copies a file from object storage to its cache first.
2. A distributed file system. DeckCast does not replace the replication of the NAS.
3. Media conversion. `dc_media` converts files. `dc_assets` only records the result as a file of the asset.
4. Rights management and metadata of the content. The library and the station server keep these.

## 2 Terms

| Term | Meaning |
| --- | --- |
| Host | A computer that reads or writes assets: a station server, a playout engine, a studio client or an ingest computer. |
| Storage | A place that holds asset files, with one root folder, or one bucket and key prefix in object storage. Examples: a share on a NAS, a folder on the disk of a playout server, the cache of an engine. |
| Mount | How one host reaches one storage: the root path of the storage on that host. |
| Volume | One name and one ID for a content space that is kept on one or more storages: NAS shares on different servers, S3 buckets or both. The storages of a volume are its members. All channels can use a volume. Each channel has its own prefix in it. See section 18. |
| Channel | One output of the station, for example FM, a web stream or TV 1. The station server defines the channels. |
| Marker | The file `.deckcast-storage.json` in the root of a storage. It holds the storage UUID. |
| Asset | One item of content, for example a song, a video clip, a logo or a graphics template. |
| File | One rendition of an asset, with a role: original, house, proxy, thumbnail, waveform or sidecar. |
| Replica | One copy of a file on one storage, at one relative path. |
| Relative path | The path of a replica below the root of its storage. It uses "/" separators and UTF-8. |
| Resolve | Find the absolute path of a readable replica of a file, for one host. |
| Object storage | A storage that keeps objects (named by keys) in buckets, through the S3 HTTP API: AWS S3, MinIO, Ceph RGW, Backblaze B2, Wasabi, Cloudflare R2 and others. |
| Backup plan | A schedule, a target storage and the rules that say what to copy and how long to keep it. |

## 3 Data model

```
host 1───* mount *───1 storage 1───* replica *───1 file *───1 asset
                          *
                          │ member of (0 or 1)
                          1
                        volume 1───* volume prefix (one for each channel)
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
| `kind` | integer | `local` (a disk in one host), `network` (a share that many hosts can mount), `removable` or `object` (S3 and compatible, section 16). |
| `purposes` | integer | A set of flags: `library`, `ingest`, `cache`, `archive`, `proxy`, `backup` (section 17). |
| `priority` | integer | A lower number is a better source. The default is 100. |
| `read_only` | 0 or 1 | When 1, no program writes to the storage. |
| `owner_host_id` | integer or NULL | The host that holds a `local` storage. NULL for a `network` storage. When the host is removed, the value becomes NULL. |
| `quota_bytes` | integer | The maximum size of the files of a `cache` storage. 0 is no limit. |
| `volume_id` | integer or NULL | The volume that the storage is a member of (section 18). NULL when the storage is not in a volume. |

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

A bundle is a file that is a folder, for example an HTML graphics template for CasparCG with its scripts and images. The hash of a bundle is the hash of a manifest: the sorted list of the relative paths, sizes and hashes of its files. The manifest has one line for each regular file, sorted by relative path in byte order: the relative path, a tab (0x09), the size in decimal, a tab, the content hash of the file, and a line feed (0x0A). A relative path has no control characters (section 4), so the tab and the line feed are not ambiguous. Names that start with `.deckcast` are not in the manifest. A copy of a bundle copies the folder to `<rel_path>.deckcast-part/` and renames the folder.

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

The scan runs in batches of 1000 rows in one transaction each, so that other programs can write between batches. It records one change for each replica that changes state. A scan of 100,000 files without hashes must take less than 10 s on a local SSD; `dc_assets_bench` measures the walk and the compare step.

Rules of the scan that phase A2 adds:

1. The scan decides all changes before it writes, with no transaction open, because hashes take time. Before it marks replicas as missing, it reads the marker again.
2. The scan does not change `pending` and `copying` replicas, because a copier owns them.
3. With `options.hash`, the scan also reads a `changed` or `corrupt` replica of the same size and time. The same hash makes it `present`, a different hash makes it `corrupt`.
4. For a rename, the scan reads only new files with the size of a missing replica whose file has a hash.

### 8.1 Hash

The hash algorithm is BLAKE3 (public domain or Apache-2.0), with a 256-bit result, written `blake3:<64 hex digits>`. It is fast (more than 1 GB/s on one core with SIMD) and it is a cryptographic hash, so that files that users upload cannot make a false match. The `content_hash` text keeps the algorithm name, so that a later version can add an algorithm.

## 9 The music library

The library keeps `track.path` as before. A program that does not use `dc_assets` works as before.

Phase A2 adds the link table `track_asset` (`track_id` unique, `asset_id`) in the module `assets`, and `adopt_tracks(store, host)`. The table `track` of `dc_library` must be in the same database. `dc_assets` reads its columns `id`, `path`, `title` and `length_ms` with SQL, so that a program such as Keep does not link `dc_library` and TagLib. For each track whose path is below the root of an online mount of the host, adopt makes an asset (kind `audio`), an `original` file and a replica with the relative path. A program that has the asset of a track then resolves the file for its own host, and uses `track.path` only when it has no asset.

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
| `track_asset` | update (a new link), remove. The entity ID is the track ID. |
| `volume` | insert, update, remove. A change of a prefix or of the members of the volume is an update of the volume. |

## 11 DeckCast Keep: the asset server

DeckCast Keep (repository `deckcast/keep`) is the asset server and its management client. Keep uses `dc_assets`. It runs on a NAS, on the station server or on its own computer.

Keep does these tasks:

1. **Queries.** It gives assets, files, replicas, storages and mounts over an HTTPS API, with search and paging.
2. **Downloads.** It sends the content of a file. A host that cannot mount a storage (for example an engine in a different building) gets its files here. Keep resolves the file for its own host and sends it, with HTTP range requests and the hash in the `Digest` header. The host writes the file to its cache with the copy steps of 7.2.
3. **Uploads.** It receives new files, writes them to an `ingest` storage with the copy steps of 7.2, and makes the asset, the `original` file and the replica.
4. **Cataloguing.** It scans storages (section 8), registers new files, and runs the copy plans of the engines (section 7).
5. **Object storage.** It reads and writes the replicas on `object` storages (section 16), so that hosts without S3 credentials get those files through Keep.
6. **Backups.** It runs the backup plans of section 17.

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
| A5 | Object storage: the `asset_object_store` table, the S3 client `dc_object`, object mounts and checks, scan, copies to and from object storage | A3 |
| A6 | Backups: the portable database export and import of `dc_db`, backup plans, runs, retention, encryption, restore | A5, Keep |
| A7 | Volumes: the `asset_volume`, `asset_volume_member` and `asset_volume_prefix` tables, channel prefixes, the volume check, the sync copy plan (section 18) | A3; A5 for object members |

## 14 Open points

1. Unicode form: macOS can give names in NFD and other systems in NFC. Decided in phase A2: the scan keeps the form that the file system gives, and a copy keeps the form of its source. A host that gives a different form finds no file at the path, and resolve with `Verify::exists` then tries the next replica.
2. Object storage: specified in section 16. Phase A5 builds it.
3. Copies between two NAS units (replication for backup): the NAS can do this. DeckCast can record the result with a scan of the second unit. A volume (section 18) with `min_copies` 0 records this replication as one volume with two members.
4. Channel keys: the station server defines the channels. Until it exists, `channel` in 18.2 is a short text key, for example `fm` or `tv1`. When the station server has a channel table, the key becomes its UUID.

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

## 16 Object storage (S3)

Phase A5 implements this section: the S3 client in `dc_object`, and the object storages in `dc_assets` (`deckcast/assets/object.hpp`). Bundles on object storages, copies between two object storages, and the profile `instance` (16.2) come later.

### 16.1 Model

A storage of kind `object` is one bucket and one key prefix in an object store that has the S3 API. Each service with the S3 API can be used, not only AWS: for example MinIO or Ceph on a local network, or another cloud provider. The table `asset_object_store` keeps its location:

| Field | Type | Rule |
| --- | --- | --- |
| `storage_id` | integer | The key. The storage must be of kind `object`. |
| `endpoint` | text | The HTTPS URL of the service, for example `https://s3.eu-west-1.amazonaws.com` or `https://minio.example.net:9000`. |
| `region` | text | The signing region, for example `eu-west-1`. MinIO and most other services accept `us-east-1`. |
| `bucket` | text | The bucket name. |
| `prefix` | text | The key prefix of the storage, for example `deckcast/media/`. Empty, or ends with `/`. |
| `path_style` | 0 or 1 | When 1, the requests use `https://endpoint/bucket/key`. When 0, `https://bucket.endpoint/key`. MinIO and Ceph usually need 1. |
| `storage_class` | text | The storage class of new objects, for example `STANDARD` or `GLACIER_IR`. Empty gives the default of the bucket. |
| `encryption` | text | The server-side encryption of new objects: empty, `AES256` or `aws:kms:<key id>`. |
| `checksums` | 0 or 1 | When 1 (the default), each write sends `x-amz-checksum-sha256`. Use 0 for a service that refuses these headers. |
| `conditional_writes` | 0 or 1 | When 1 (the default), a write that must not replace an object sends `If-None-Match: *`. Use 0 for a service without it; then the writer reads the key first. |

The key of a replica is `prefix + rel_path`. The relative path rules of section 4 stay the same. The marker is the object `prefix + ".deckcast-storage.json"`.

The default `priority` of an object storage is 500, so that a host uses a disk replica first. Object storage often costs money for each request and for each byte that leaves it.

### 16.2 Credentials

The database never holds an access key. A host that can reach an object storage has a mount of it. For an object storage, the `root` of the mount is the name of a credential profile on that host. The host gets the keys of the profile from, in this order:

1. The variables `DECKCAST_S3_<PROFILE>_ACCESS_KEY_ID` and `DECKCAST_S3_<PROFILE>_SECRET_ACCESS_KEY` (the profile name in upper case, with `_` for other characters).
2. The file `object-credentials.json` in the system settings folder, then in the user settings folder. The file has one object for each profile: `{"media": {"access_key_id": "...", "secret_access_key": "..."}}`. Only the account of the program can read the file.
3. The instance role of the cloud computer, when the profile is `instance`.

Give each host the smallest permissions that it needs. A host that only reads has no write or delete permission. The backup profile of section 17 has no delete permission when the bucket uses object lock.

### 16.3 Mount check

The mount check (5.2) of an object storage reads the marker object with `HEAD` and `GET`:

| Result | Condition | State |
| --- | --- | --- |
| Online | The marker object exists and has the UUID of the storage. | `online` |
| Offline | The service cannot be reached, the credentials are refused, or the marker does not exist. | `offline` |
| Mismatch | The marker has a different UUID. | `mismatch` |

`prepare_root()` writes the marker object. It does not replace a marker with a different UUID.

### 16.4 Resolve and sources

`resolve()` gives a path on a disk. An object replica has no path, so resolve does not use it. `sources()` gives object replicas, after the disk replicas. A host that needs a file that is only in object storage copies it to its cache first (section 7), or gets it from Keep. Keep can also answer a download with a redirect to a presigned URL that is valid for 15 minutes, when the storage permits it, so that the bytes do not go through Keep.

### 16.5 Read, write and verify

1. **Read.** A copy from object storage uses `GET` with ranges of 8 MiB, so that a stopped copy continues at the last good range.
2. **Write.** A file smaller than 64 MiB uses one `PUT`. A larger file uses a multipart upload with parts of 64 MiB (at most 10,000 parts, so at most 625 GiB). An upload that stops is continued with the same upload ID. A clean-up aborts multipart uploads that are older than 24 hours.
3. **Verify in transit.** Each `PUT` and each part has the `x-amz-checksum-sha256` header, so that the service refuses a damaged part. When `checksums` is 0, the signed `x-amz-content-sha256` header does the same check.
4. **Verify the content.** The object has the metadata `x-amz-meta-deckcast-blake3` with the BLAKE3 hash of the file. The copier computes the hash while it reads or writes, as in 7.2.
5. **No rename.** Object storage has no rename. A copy writes the final key directly: the object is not visible until the `PUT` or the multipart upload completes. A move is a copy and a delete.

### 16.6 Scan

The scan (section 8) of an object storage lists the keys below the prefix with `ListObjectsV2`, 1000 keys for each request. It compares the size and the `Last-Modified` time of each object with the replica. It does not read the objects, except to compute a hash that is missing. The rule of 5.2 stays: a scan of an `offline` object storage does not mark replicas missing.

### 16.7 The S3 client

The library `dc_object` (layer 3, phase A5) has the S3 client. It uses the HTTP client of `dc_net` (libcurl). It has its own SHA-256 and HMAC-SHA-256 for AWS Signature Version 4, so it does not need OpenSSL. It supports only the operations above: `HeadObject`, `GetObject` with a range, `PutObject`, the multipart operations, `ListObjectsV2`, `DeleteObject`, `CopyObject` and presigned `GET` URLs. It does not use the AWS SDK, which is large and is not necessary for these operations. The tests run against MinIO in CI. `docs/modules/object.md` describes the API.

## 17 Backups

Phase A6 implements this section. Keep runs the backups, so that one program does it for the station. The playout and station plan specifies the station side: when the station server starts a backup, and how a person restores the station.

### 17.1 What a backup holds

| Part | Contents |
| --- | --- |
| Database | All the tables of all modules of the DeckCast database: library, schedule, logs, assets, Keep (users and token hashes) and others. |
| Assets | The files of the assets that the plan selects. |
| Settings | The settings files of Keep and of the station server that the plan names. Not the credential files of 16.2. |

### 17.2 Backup storage

The target of a backup plan is a storage with the purpose `backup`. It can be of each kind: `local`, `network`, `removable` or `object`. Use a target in a different place from the database and the library, for example a bucket in a different region or a removable drive that goes off site.

For a target of kind `object`, enable versioning on the bucket, and object lock (compliance mode) for the retention time of the plan. Then a program or a person with stolen keys cannot delete or replace the backups (ransomware). Keep never needs delete permission on a bucket with object lock: the lifecycle rules of the bucket remove the old versions.

### 17.3 The database backup

`dc_db` exports the database to a portable archive. The archive restores to each back end, so that it can also move a station from SQLite to PostgreSQL.

1. The archive is `deckcast-db-<host>-<yyyymmddThhmmssZ>.dcbak`: a tar file, compressed with zlib (gzip).
2. It has `manifest.json` (the format version, the time, the back end, the schema version of each module, and the row count and SHA-256 hash of each table file), then one file for each table with one JSON object for each row (JSON Lines).
3. The export reads all tables in one read-only transaction with a snapshot (repeatable read or serializable), so that the archive is consistent. SQLite reads with a read transaction while other programs write in WAL mode.
4. Binary values are base64 text. Times stay as integers. The export keeps the IDs, so that the references between tables stay correct.
5. The import goes to an empty database only. It makes the schema with the migrations of each module, then inserts the rows in the order of the foreign keys, then sets the identity counters after the highest ID.
6. When the plan has a key file, Keep encrypts the archive with AES-256-GCM before it leaves the computer. The archive name then ends with `.dcbak.enc`. The key file is 32 random bytes; keep a copy of it away from the backups. Without the key, nobody can restore the archive. The library `dc_backup` does the encryption with the crypto library of OpenSSL 3 (a vetted implementation; core does not have its own AES). The file is cut into chunks of 1 MiB, each with its own tag, so that a damaged, reordered or short file is found (`docs/modules/backup.md`).

A large server database can also use the tools of its back end (`pg_dump`, `mariadb-dump`, SQL Server backups). The portable archive is still the format that DeckCast tests and can restore.

### 17.4 The asset backup

An asset backup makes sure that each selected file has a `present` replica on the backup storage. It is incremental: it copies only the files that have no replica there, or whose hash changed.

1. The plan selects assets by kind, by state (`active` by default; `archived` too when the plan says so) and by storage (for example, all files on the library storage).
2. The copy uses the steps of 7.2 and 16.5, with the hash check. The source is the best replica for the Keep host.
3. The key of a backup replica is the relative path of its source. When two sources have the same relative path, the second gets `<asset uuid>/<file name>`.
4. A backup replica is never removed by the cache policy (7.4). When an asset is deleted, its backup replicas stay for the retention time of the plan, then the clean-up removes them.
5. Each week, the plan verifies a sample of its backup replicas (1 % by default, at least 100 files): it reads them and compares the hash. A replica with a different hash becomes `corrupt`, and the next run copies it again.

### 17.5 Backup plans and runs

Keep keeps the plans in the table `keep_backup_plan`:

| Field | Rule |
| --- | --- |
| `name` | A name for people, for example "Nightly to S3". |
| `parts` | A set of flags: `database`, `assets`, `settings`. |
| `target_storage_id` | The backup storage. |
| `schedule` | A cron expression with five fields (minute, hour, day of month, month, day of week), in the time zone of the plan. Example: `30 2 * * *` is each day at 02:30. |
| `time_zone` | An IANA time zone, for example `Europe/London`. A time that does not exist on the day that the clocks go forward runs at the next valid minute. A time that occurs two times runs one time. |
| `selection` | JSON: the asset filters of 17.4. |
| `retention` | JSON: how many database archives to keep. The default is the last 7 daily, the last 4 weekly (the first of each week) and the last 12 monthly. Asset replicas of deleted assets stay for 30 days by default. |
| `key_file` | The path of the encryption key on the Keep host, or empty. |
| `enabled` | 0 or 1. |
| `next_run_ms` | The time of the next run. |

Each run is a row in `keep_backup_run`: the plan, the start and end times, the state (`running`, `succeeded`, `failed`, `cancelled`), the number and size of the copied files, the archive name and a message. A run takes a row lock on its plan, so that two Keep servers do not run the same plan. A run that was missed while Keep was stopped runs when Keep starts, one time.

A failed run is retried after 15 minutes, at most 3 times. When the last retry fails, Keep records an error in the log of the station, so that the station server can alert a person.

### 17.6 Restore

1. **Database.** `keepctl restore-db <archive> --to <database profile>` imports an archive into an empty database (17.3). It refuses a database that has tables.
2. **Assets.** The backup replicas are normal replicas. After a restore of the database, the backup storage is a source: a copy plan with the library storage as the target copies the files back. A host can also mount the backup storage and play from it when it is a disk.
3. **Test.** A plan can have a monthly restore test: Keep imports the newest archive into a temporary SQLite database and compares the row counts with the manifest.

### 17.7 Example: nightly backup to S3 and a removable drive

```mermaid
flowchart LR
    DB[("Central database")]
    NAS[/"NAS media<br/>network, library"/]
    KEEP["DeckCast Keep<br/>backup plans"]
    S3[/"S3 bucket, other region<br/>object, backup<br/>versioning and object lock"/]
    USB[/"Removable drive<br/>removable, backup<br/>taken off site each week"/]

    DB -- "portable export<br/>(encrypted)" --> KEEP
    NAS -- "new and changed files" --> KEEP
    KEEP -- "plan 'Nightly to S3'<br/>02:30 each day" --> S3
    KEEP -- "plan 'Weekly drive'<br/>Sunday 04:00" --> USB
```

## 18 Volumes

A volume is one name and one ID for a content space. The content can be on more than one storage: two NAS units in different racks, a NAS and an S3 bucket, or three buckets in different regions. People and programs refer to the volume. They do not need to know which server or bucket holds a file. The volume is not the property of one channel: all channels can use it, and each channel has its own prefix in it.

A volume does not replace a storage. A storage stays one root folder or one bucket and prefix, with its marker, mounts and replicas. A volume is a group of storages, its *members*. Resolve, scan and copy still work on storages.

### 18.1 Volume

Table `asset_volume`:

| Field | Type | Rule |
| --- | --- | --- |
| `id` | integer | The database key. |
| `uuid` | text | The volume identity. It is unique. |
| `name` | text | A name for people, for example "media". It is unique. |
| `purposes` | integer | The same flags as a storage (3.2). The members of the volume use these purposes. |
| `min_copies` | integer | The number of members that must have a `present` replica of each file. 0 means all members (a mirror). The default is 0. |

Table `asset_volume_member`:

| Field | Type | Rule |
| --- | --- | --- |
| `storage_id` | integer | The storage. It is the key: a storage is a member of at most one volume. |
| `volume_id` | integer | The volume. |

A `cache` storage is not a member of a volume: it holds copies for one host only. A storage with no member row works as before this section. (A table, and not a column of `asset_storage`, keeps the migration to new tables only, which MySQL can run again safely.)

Rules:

1. All members of a volume use the same relative paths. A file has the same `rel_path` on each member that holds it.
2. The marker of a member (5.1) also holds the volume UUID: `{"format": 2, "storage": "...", "volume": "...", ...}`. A program that reads format 1 ignores the volume.
3. A volume that has members cannot be removed. Remove the members from the volume first. A member that is removed from the volume keeps its replicas.

### 18.2 Channel prefixes

Table `asset_volume_prefix`:

| Field | Type | Rule |
| --- | --- | --- |
| `volume_id` | integer | The volume. |
| `channel` | text | The key of the channel (open point 4 of section 14). The empty text is the shared prefix: files that all channels use. |
| `prefix` | text | A relative path (section 4) that ends with "/", for example `radio/fm/`. |

(`volume_id`, `channel`) is unique, and (`volume_id`, `prefix`) is unique.

Rules:

1. A prefix is not below another prefix of the same volume. For example, `radio/` and `radio/fm/` cannot both be prefixes of one volume. This rule makes the channel of each file clear.
2. One volume can have different prefixes for different channels. The same channel can have a different prefix in each volume.
3. A new file for a channel goes below the prefix of that channel. An upload to Keep (11) sets the channel. A file with no channel goes below the shared prefix.
4. A file that is below no prefix belongs to no channel. A scan reports it, and does not move it.
5. A change of a prefix does not move files. To move the files of a channel, a copy job copies them to the new prefix on each member, and then removes the old replicas.

`channel_of(volume, rel_path)` gives the channel of a path, and `prefix_of(volume, channel)` gives the prefix. A query for the assets of one channel on a volume is a query on the replicas of the members whose `rel_path` starts with the prefix of that channel.

### 18.3 Resolve and volumes

Resolve (section 6) does not change: it looks at the replicas of a file on all storages, and members are storages. Thus when one member is offline on a host, resolve gives the path on the next member that the host can read, in the order of section 6. The `priority` of each member sets which member a host reads first.

`resolve(file, host, volume)` limits the result to the members of one volume (`ResolveOptions::volume`). `volume_of(storage)` gives the volume of a storage.

### 18.4 Volume check and sync

`check_volume(volume)` counts, for each file that has a replica on a member, the members that have a `present` replica:

| Result | Condition |
| --- | --- |
| Complete | Each file has at least `min_copies` present replicas (or one on each member when `min_copies` is 0). |
| Degraded | At least one file has fewer, but each file has one present replica. |
| At risk | At least one file has no present replica on a member, only `missing`, `changed` or `corrupt` ones. |

The rule of 5.2 stays: a replica on a member that is offline on all hosts is not counted as missing. The check reports it as unknown.

`plan_volume_sync(volume)` makes the copy jobs (section 7.1) that bring each file to `min_copies` members. For a source it uses the resolve order of the host that runs the copies. For a target it picks the member with the most free space that does not have the file. Keep runs it after an upload, after a scan of a member, and on a schedule.

### 18.5 Example

```mermaid
flowchart LR
    subgraph VOL["Volume 'media' (min_copies 0: mirror)"]
        N1[/"nas-01 media share<br/>priority 10"/]
        N2[/"nas-02 media share<br/>priority 20"/]
        S3[/"s3://dc-media<br/>priority 90"/]
    end
    FM["Channel FM<br/>prefix radio/fm/"]
    WEB["Channel web stream<br/>prefix radio/web/"]
    TV["Channel TV 1<br/>prefix tv/ch1/"]
    SH["Shared<br/>prefix shared/"]
    FM --- VOL
    WEB --- VOL
    TV --- VOL
    SH --- VOL
```

When nas-01 is offline on a TV engine, the engine resolves its files on nas-02. When both NAS units fail, Keep sends the files from the S3 member (section 16.4).


// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "schema.hpp"

#include <string_view>

namespace dc::assets::detail {

namespace {

// All back ends have the same tables and column names. The names avoid words that a back end
// reserves (role, size, root, read_only). The foreign keys do not cascade from hosts and storages,
// because SQL Server refuses two cascade paths to one table: the store removes the mounts first.
// Only asset -> asset_file -> asset_replica cascades.
//
// rel_path has at most 400 characters (see paths.hpp), because the unique key
// (storage_id, rel_path) must fit the index key limit of each server.

/// Version 1 for SQLite.
constexpr std::string_view sqlite_v1 = R"sql(
CREATE TABLE asset_host (
    id INTEGER PRIMARY KEY,
    uuid TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL DEFAULT '',
    host_role TEXT NOT NULL DEFAULT '',
    last_seen_ms INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE asset_storage (
    id INTEGER PRIMARY KEY,
    uuid TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL DEFAULT '',
    kind INTEGER NOT NULL,
    purposes INTEGER NOT NULL DEFAULT 1,
    priority INTEGER NOT NULL DEFAULT 100,
    is_read_only INTEGER NOT NULL DEFAULT 0,
    owner_host_id INTEGER REFERENCES asset_host (id),
    quota_bytes INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE asset_mount (
    host_id INTEGER NOT NULL REFERENCES asset_host (id),
    storage_id INTEGER NOT NULL REFERENCES asset_storage (id),
    root_path TEXT NOT NULL,
    enabled INTEGER NOT NULL DEFAULT 1,
    state INTEGER NOT NULL DEFAULT 0,
    checked_ms INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (host_id, storage_id)
);
CREATE INDEX asset_mount_storage ON asset_mount (storage_id);

CREATE TABLE asset (
    id INTEGER PRIMARY KEY,
    uuid TEXT NOT NULL UNIQUE,
    kind INTEGER NOT NULL,
    title TEXT NOT NULL DEFAULT '',
    state INTEGER NOT NULL DEFAULT 1,
    created_ms INTEGER NOT NULL,
    updated_ms INTEGER NOT NULL
);

CREATE TABLE asset_file (
    id INTEGER PRIMARY KEY,
    asset_id INTEGER NOT NULL REFERENCES asset (id) ON DELETE CASCADE,
    file_role INTEGER NOT NULL,
    name TEXT NOT NULL DEFAULT '',
    media_type TEXT NOT NULL DEFAULT '',
    file_size INTEGER NOT NULL DEFAULT 0,
    content_hash TEXT NOT NULL DEFAULT '',
    duration_ms INTEGER NOT NULL DEFAULT 0,
    is_bundle INTEGER NOT NULL DEFAULT 0,
    UNIQUE (asset_id, file_role, name)
);

CREATE TABLE asset_replica (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES asset_file (id) ON DELETE CASCADE,
    storage_id INTEGER NOT NULL REFERENCES asset_storage (id),
    rel_path TEXT NOT NULL,
    file_size INTEGER NOT NULL DEFAULT 0,
    file_mtime INTEGER NOT NULL DEFAULT 0,
    state INTEGER NOT NULL DEFAULT 1,
    verified_ms INTEGER NOT NULL DEFAULT 0,
    last_used_ms INTEGER NOT NULL DEFAULT 0,
    pinned_until_ms INTEGER NOT NULL DEFAULT 0,
    UNIQUE (storage_id, rel_path),
    UNIQUE (file_id, storage_id)
);
)sql";

/// Version 1 for MySQL and MariaDB. Each statement is safe to run again, because a DDL statement
/// ends the transaction. Paths and UUIDs use a binary collation, so that case counts.
constexpr std::string_view mysql_v1 = R"sql(
CREATE TABLE IF NOT EXISTS asset_host (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    uuid VARCHAR(36) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    name VARCHAR(1000) NOT NULL DEFAULT '',
    host_role VARCHAR(200) NOT NULL DEFAULT '',
    last_seen_ms BIGINT NOT NULL DEFAULT 0,
    UNIQUE KEY asset_host_uuid (uuid)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_storage (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    uuid VARCHAR(36) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    name VARCHAR(1000) NOT NULL DEFAULT '',
    kind INT NOT NULL,
    purposes BIGINT NOT NULL DEFAULT 1,
    priority INT NOT NULL DEFAULT 100,
    is_read_only INT NOT NULL DEFAULT 0,
    owner_host_id BIGINT,
    quota_bytes BIGINT NOT NULL DEFAULT 0,
    UNIQUE KEY asset_storage_uuid (uuid),
    FOREIGN KEY (owner_host_id) REFERENCES asset_host (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_mount (
    host_id BIGINT NOT NULL,
    storage_id BIGINT NOT NULL,
    root_path TEXT NOT NULL,
    enabled INT NOT NULL DEFAULT 1,
    state INT NOT NULL DEFAULT 0,
    checked_ms BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (host_id, storage_id),
    KEY asset_mount_storage (storage_id),
    FOREIGN KEY (host_id) REFERENCES asset_host (id),
    FOREIGN KEY (storage_id) REFERENCES asset_storage (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    uuid VARCHAR(36) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    kind INT NOT NULL,
    title TEXT NOT NULL DEFAULT (''),
    state INT NOT NULL DEFAULT 1,
    created_ms BIGINT NOT NULL,
    updated_ms BIGINT NOT NULL,
    UNIQUE KEY asset_uuid (uuid)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_file (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    asset_id BIGINT NOT NULL,
    file_role INT NOT NULL,
    name VARCHAR(200) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL DEFAULT '',
    media_type VARCHAR(255) NOT NULL DEFAULT '',
    file_size BIGINT NOT NULL DEFAULT 0,
    content_hash VARCHAR(200) NOT NULL DEFAULT '',
    duration_ms BIGINT NOT NULL DEFAULT 0,
    is_bundle INT NOT NULL DEFAULT 0,
    UNIQUE KEY asset_file_role (asset_id, file_role, name),
    FOREIGN KEY (asset_id) REFERENCES asset (id) ON DELETE CASCADE
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_replica (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    file_id BIGINT NOT NULL,
    storage_id BIGINT NOT NULL,
    rel_path VARCHAR(400) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL,
    file_size BIGINT NOT NULL DEFAULT 0,
    file_mtime BIGINT NOT NULL DEFAULT 0,
    state INT NOT NULL DEFAULT 1,
    verified_ms BIGINT NOT NULL DEFAULT 0,
    last_used_ms BIGINT NOT NULL DEFAULT 0,
    pinned_until_ms BIGINT NOT NULL DEFAULT 0,
    UNIQUE KEY asset_replica_path (storage_id, rel_path),
    UNIQUE KEY asset_replica_file (file_id, storage_id),
    FOREIGN KEY (file_id) REFERENCES asset_file (id) ON DELETE CASCADE,
    FOREIGN KEY (storage_id) REFERENCES asset_storage (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;
)sql";

/// Version 1 for PostgreSQL. Text compares count case by default.
constexpr std::string_view postgresql_v1 = R"sql(
CREATE TABLE asset_host (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name TEXT NOT NULL DEFAULT '',
    host_role TEXT NOT NULL DEFAULT '',
    last_seen_ms BIGINT NOT NULL DEFAULT 0
);

CREATE TABLE asset_storage (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name TEXT NOT NULL DEFAULT '',
    kind INTEGER NOT NULL,
    purposes BIGINT NOT NULL DEFAULT 1,
    priority INTEGER NOT NULL DEFAULT 100,
    is_read_only INTEGER NOT NULL DEFAULT 0,
    owner_host_id BIGINT REFERENCES asset_host (id),
    quota_bytes BIGINT NOT NULL DEFAULT 0
);

CREATE TABLE asset_mount (
    host_id BIGINT NOT NULL REFERENCES asset_host (id),
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    root_path TEXT NOT NULL,
    enabled INTEGER NOT NULL DEFAULT 1,
    state INTEGER NOT NULL DEFAULT 0,
    checked_ms BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (host_id, storage_id)
);
CREATE INDEX asset_mount_storage ON asset_mount (storage_id);

CREATE TABLE asset (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    kind INTEGER NOT NULL,
    title TEXT NOT NULL DEFAULT '',
    state INTEGER NOT NULL DEFAULT 1,
    created_ms BIGINT NOT NULL,
    updated_ms BIGINT NOT NULL
);

CREATE TABLE asset_file (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE,
    file_role INTEGER NOT NULL,
    name VARCHAR(200) NOT NULL DEFAULT '',
    media_type VARCHAR(255) NOT NULL DEFAULT '',
    file_size BIGINT NOT NULL DEFAULT 0,
    content_hash VARCHAR(200) NOT NULL DEFAULT '',
    duration_ms BIGINT NOT NULL DEFAULT 0,
    is_bundle INTEGER NOT NULL DEFAULT 0,
    CONSTRAINT asset_file_role UNIQUE (asset_id, file_role, name)
);

CREATE TABLE asset_replica (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    file_id BIGINT NOT NULL REFERENCES asset_file (id) ON DELETE CASCADE,
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    rel_path VARCHAR(400) NOT NULL,
    file_size BIGINT NOT NULL DEFAULT 0,
    file_mtime BIGINT NOT NULL DEFAULT 0,
    state INTEGER NOT NULL DEFAULT 1,
    verified_ms BIGINT NOT NULL DEFAULT 0,
    last_used_ms BIGINT NOT NULL DEFAULT 0,
    pinned_until_ms BIGINT NOT NULL DEFAULT 0,
    CONSTRAINT asset_replica_path UNIQUE (storage_id, rel_path),
    CONSTRAINT asset_replica_file UNIQUE (file_id, storage_id)
);
)sql";

/// Version 1 for SQL Server. NVARCHAR keeps Unicode. The paths and names use a binary collation,
/// so that case counts as on the other back ends.
constexpr std::string_view sqlserver_v1 = R"sql(
CREATE TABLE asset_host (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    uuid VARCHAR(36) COLLATE Latin1_General_BIN2 NOT NULL,
    name NVARCHAR(1000) NOT NULL DEFAULT '',
    host_role NVARCHAR(200) NOT NULL DEFAULT '',
    last_seen_ms BIGINT NOT NULL DEFAULT 0,
    CONSTRAINT asset_host_uuid UNIQUE (uuid)
);

CREATE TABLE asset_storage (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    uuid VARCHAR(36) COLLATE Latin1_General_BIN2 NOT NULL,
    name NVARCHAR(1000) NOT NULL DEFAULT '',
    kind INT NOT NULL,
    purposes BIGINT NOT NULL DEFAULT 1,
    priority INT NOT NULL DEFAULT 100,
    is_read_only INT NOT NULL DEFAULT 0,
    owner_host_id BIGINT REFERENCES asset_host (id),
    quota_bytes BIGINT NOT NULL DEFAULT 0,
    CONSTRAINT asset_storage_uuid UNIQUE (uuid)
);

CREATE TABLE asset_mount (
    host_id BIGINT NOT NULL REFERENCES asset_host (id),
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    root_path NVARCHAR(MAX) NOT NULL,
    enabled INT NOT NULL DEFAULT 1,
    state INT NOT NULL DEFAULT 0,
    checked_ms BIGINT NOT NULL DEFAULT 0,
    PRIMARY KEY (host_id, storage_id)
);
CREATE INDEX asset_mount_storage ON asset_mount (storage_id);

CREATE TABLE asset (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    uuid VARCHAR(36) COLLATE Latin1_General_BIN2 NOT NULL,
    kind INT NOT NULL,
    title NVARCHAR(MAX) NOT NULL DEFAULT '',
    state INT NOT NULL DEFAULT 1,
    created_ms BIGINT NOT NULL,
    updated_ms BIGINT NOT NULL,
    CONSTRAINT asset_uuid UNIQUE (uuid)
);

CREATE TABLE asset_file (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE,
    file_role INT NOT NULL,
    name NVARCHAR(200) COLLATE Latin1_General_BIN2 NOT NULL DEFAULT '',
    media_type NVARCHAR(255) NOT NULL DEFAULT '',
    file_size BIGINT NOT NULL DEFAULT 0,
    content_hash VARCHAR(200) NOT NULL DEFAULT '',
    duration_ms BIGINT NOT NULL DEFAULT 0,
    is_bundle INT NOT NULL DEFAULT 0,
    CONSTRAINT asset_file_role UNIQUE (asset_id, file_role, name)
);

CREATE TABLE asset_replica (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    file_id BIGINT NOT NULL REFERENCES asset_file (id) ON DELETE CASCADE,
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    rel_path NVARCHAR(400) COLLATE Latin1_General_BIN2 NOT NULL,
    file_size BIGINT NOT NULL DEFAULT 0,
    file_mtime BIGINT NOT NULL DEFAULT 0,
    state INT NOT NULL DEFAULT 1,
    verified_ms BIGINT NOT NULL DEFAULT 0,
    last_used_ms BIGINT NOT NULL DEFAULT 0,
    pinned_until_ms BIGINT NOT NULL DEFAULT 0,
    CONSTRAINT asset_replica_path UNIQUE (storage_id, rel_path),
    CONSTRAINT asset_replica_file UNIQUE (file_id, storage_id)
);
)sql";

/// Version 1 for Firebird. An index key holds at most a quarter of the page, so the indexed text
/// columns have lengths.
constexpr std::string_view firebird_v1 = R"sql(
CREATE TABLE asset_host (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name VARCHAR(1000) DEFAULT '' NOT NULL,
    host_role VARCHAR(200) DEFAULT '' NOT NULL,
    last_seen_ms BIGINT DEFAULT 0 NOT NULL
);

CREATE TABLE asset_storage (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name VARCHAR(1000) DEFAULT '' NOT NULL,
    kind INTEGER NOT NULL,
    purposes BIGINT DEFAULT 1 NOT NULL,
    priority INTEGER DEFAULT 100 NOT NULL,
    is_read_only INTEGER DEFAULT 0 NOT NULL,
    owner_host_id BIGINT REFERENCES asset_host (id),
    quota_bytes BIGINT DEFAULT 0 NOT NULL
);

CREATE TABLE asset_mount (
    host_id BIGINT NOT NULL REFERENCES asset_host (id),
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    root_path VARCHAR(4000) NOT NULL,
    enabled INTEGER DEFAULT 1 NOT NULL,
    state INTEGER DEFAULT 0 NOT NULL,
    checked_ms BIGINT DEFAULT 0 NOT NULL,
    PRIMARY KEY (host_id, storage_id)
);
CREATE INDEX asset_mount_storage ON asset_mount (storage_id);

CREATE TABLE asset (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    kind INTEGER NOT NULL,
    title VARCHAR(1000) DEFAULT '' NOT NULL,
    state INTEGER DEFAULT 1 NOT NULL,
    created_ms BIGINT NOT NULL,
    updated_ms BIGINT NOT NULL
);

CREATE TABLE asset_file (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE,
    file_role INTEGER NOT NULL,
    name VARCHAR(200) DEFAULT '' NOT NULL,
    media_type VARCHAR(255) DEFAULT '' NOT NULL,
    file_size BIGINT DEFAULT 0 NOT NULL,
    content_hash VARCHAR(200) DEFAULT '' NOT NULL,
    duration_ms BIGINT DEFAULT 0 NOT NULL,
    is_bundle INTEGER DEFAULT 0 NOT NULL,
    CONSTRAINT asset_file_role UNIQUE (asset_id, file_role, name)
);

CREATE TABLE asset_replica (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    file_id BIGINT NOT NULL REFERENCES asset_file (id) ON DELETE CASCADE,
    storage_id BIGINT NOT NULL REFERENCES asset_storage (id),
    rel_path VARCHAR(400) NOT NULL,
    file_size BIGINT DEFAULT 0 NOT NULL,
    file_mtime BIGINT DEFAULT 0 NOT NULL,
    state INTEGER DEFAULT 1 NOT NULL,
    verified_ms BIGINT DEFAULT 0 NOT NULL,
    last_used_ms BIGINT DEFAULT 0 NOT NULL,
    pinned_until_ms BIGINT DEFAULT 0 NOT NULL,
    CONSTRAINT asset_replica_path UNIQUE (storage_id, rel_path),
    CONSTRAINT asset_replica_file UNIQUE (file_id, storage_id)
);
)sql";

// Version 2 adds the links of the tracks of dc_library. track_id has no foreign key, because the
// table "track" is in a different module and can be absent. adopt_tracks() removes links of tracks
// that are gone.

/// Version 2 for SQLite.
constexpr std::string_view sqlite_v2 = R"sql(
CREATE TABLE track_asset (
    track_id INTEGER PRIMARY KEY,
    asset_id INTEGER NOT NULL REFERENCES asset (id) ON DELETE CASCADE
);
CREATE INDEX track_asset_asset ON track_asset (asset_id);
)sql";

/// Version 2 for MySQL and MariaDB. The statement is safe to run again.
constexpr std::string_view mysql_v2 = R"sql(
CREATE TABLE IF NOT EXISTS track_asset (
    track_id BIGINT NOT NULL PRIMARY KEY,
    asset_id BIGINT NOT NULL,
    KEY track_asset_asset (asset_id),
    FOREIGN KEY (asset_id) REFERENCES asset (id) ON DELETE CASCADE
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;
)sql";

/// Version 2 for PostgreSQL.
constexpr std::string_view postgresql_v2 = R"sql(
CREATE TABLE track_asset (
    track_id BIGINT NOT NULL PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE
);
CREATE INDEX track_asset_asset ON track_asset (asset_id);
)sql";

/// Version 2 for SQL Server.
constexpr std::string_view sqlserver_v2 = R"sql(
CREATE TABLE track_asset (
    track_id BIGINT NOT NULL PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE
);
CREATE INDEX track_asset_asset ON track_asset (asset_id);
)sql";

/// Version 2 for Firebird.
constexpr std::string_view firebird_v2 = R"sql(
CREATE TABLE track_asset (
    track_id BIGINT NOT NULL PRIMARY KEY,
    asset_id BIGINT NOT NULL REFERENCES asset (id) ON DELETE CASCADE
);
CREATE INDEX track_asset_asset ON track_asset (asset_id);
)sql";

/// Version 3 for SQLite.
constexpr std::string_view sqlite_v3 = R"sql(
CREATE TABLE asset_object_store (
    storage_id INTEGER PRIMARY KEY REFERENCES asset_storage (id),
    endpoint TEXT NOT NULL,
    region TEXT NOT NULL DEFAULT 'us-east-1',
    bucket TEXT NOT NULL,
    key_prefix TEXT NOT NULL DEFAULT '',
    path_style INTEGER NOT NULL DEFAULT 1,
    storage_class TEXT NOT NULL DEFAULT '',
    encryption TEXT NOT NULL DEFAULT '',
    checksums INTEGER NOT NULL DEFAULT 1,
    conditional_writes INTEGER NOT NULL DEFAULT 1
);
)sql";

/// Version 3 for MySQL and MariaDB. The statement is safe to run again.
constexpr std::string_view mysql_v3 = R"sql(
CREATE TABLE IF NOT EXISTS asset_object_store (
    storage_id BIGINT NOT NULL PRIMARY KEY,
    endpoint VARCHAR(1000) NOT NULL,
    region VARCHAR(100) NOT NULL DEFAULT 'us-east-1',
    bucket VARCHAR(255) NOT NULL,
    key_prefix VARCHAR(1000) NOT NULL DEFAULT '',
    path_style INT NOT NULL DEFAULT 1,
    storage_class VARCHAR(100) NOT NULL DEFAULT '',
    encryption VARCHAR(1000) NOT NULL DEFAULT '',
    checksums INT NOT NULL DEFAULT 1,
    conditional_writes INT NOT NULL DEFAULT 1,
    FOREIGN KEY (storage_id) REFERENCES asset_storage (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;
)sql";

/// Version 3 for PostgreSQL.
constexpr std::string_view postgresql_v3 = R"sql(
CREATE TABLE asset_object_store (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    endpoint TEXT NOT NULL,
    region TEXT NOT NULL DEFAULT 'us-east-1',
    bucket TEXT NOT NULL,
    key_prefix TEXT NOT NULL DEFAULT '',
    path_style INTEGER NOT NULL DEFAULT 1,
    storage_class TEXT NOT NULL DEFAULT '',
    encryption TEXT NOT NULL DEFAULT '',
    checksums INTEGER NOT NULL DEFAULT 1,
    conditional_writes INTEGER NOT NULL DEFAULT 1
);
)sql";

/// Version 3 for SQL Server.
constexpr std::string_view sqlserver_v3 = R"sql(
CREATE TABLE asset_object_store (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    endpoint NVARCHAR(1000) NOT NULL,
    region NVARCHAR(100) NOT NULL DEFAULT 'us-east-1',
    bucket NVARCHAR(255) NOT NULL,
    key_prefix NVARCHAR(1000) NOT NULL DEFAULT '',
    path_style INT NOT NULL DEFAULT 1,
    storage_class NVARCHAR(100) NOT NULL DEFAULT '',
    encryption NVARCHAR(1000) NOT NULL DEFAULT '',
    checksums INT NOT NULL DEFAULT 1,
    conditional_writes INT NOT NULL DEFAULT 1
);
)sql";

/// Version 3 for Firebird.
constexpr std::string_view firebird_v3 = R"sql(
CREATE TABLE asset_object_store (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    endpoint VARCHAR(1000) NOT NULL,
    region VARCHAR(100) DEFAULT 'us-east-1' NOT NULL,
    bucket VARCHAR(255) NOT NULL,
    key_prefix VARCHAR(1000) DEFAULT '' NOT NULL,
    path_style INTEGER DEFAULT 1 NOT NULL,
    storage_class VARCHAR(100) DEFAULT '' NOT NULL,
    encryption VARCHAR(1000) DEFAULT '' NOT NULL,
    checksums INTEGER DEFAULT 1 NOT NULL,
    conditional_writes INTEGER DEFAULT 1 NOT NULL
);
)sql";

/// Version 4 for SQLite: volumes, their members and their channel prefixes (spec section 18).
constexpr std::string_view sqlite_v4 = R"sql(
CREATE TABLE asset_volume (
    id INTEGER PRIMARY KEY,
    uuid TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL UNIQUE,
    purposes INTEGER NOT NULL DEFAULT 1,
    min_copies INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE asset_volume_member (
    storage_id INTEGER PRIMARY KEY REFERENCES asset_storage (id),
    volume_id INTEGER NOT NULL REFERENCES asset_volume (id)
);
CREATE INDEX asset_volume_member_volume ON asset_volume_member (volume_id);

CREATE TABLE asset_volume_prefix (
    volume_id INTEGER NOT NULL REFERENCES asset_volume (id),
    channel TEXT NOT NULL,
    prefix TEXT NOT NULL,
    PRIMARY KEY (volume_id, channel),
    UNIQUE (volume_id, prefix)
);
)sql";

/// Version 4 for MySQL and MariaDB. The statements are safe to run again.
constexpr std::string_view mysql_v4 = R"sql(
CREATE TABLE IF NOT EXISTS asset_volume (
    id BIGINT AUTO_INCREMENT PRIMARY KEY,
    uuid VARCHAR(36) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    name VARCHAR(200) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL,
    purposes BIGINT NOT NULL DEFAULT 1,
    min_copies INT NOT NULL DEFAULT 0,
    UNIQUE KEY asset_volume_uuid (uuid),
    UNIQUE KEY asset_volume_name (name)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_volume_member (
    storage_id BIGINT NOT NULL PRIMARY KEY,
    volume_id BIGINT NOT NULL,
    KEY asset_volume_member_volume (volume_id),
    FOREIGN KEY (storage_id) REFERENCES asset_storage (id),
    FOREIGN KEY (volume_id) REFERENCES asset_volume (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;

CREATE TABLE IF NOT EXISTS asset_volume_prefix (
    volume_id BIGINT NOT NULL,
    channel VARCHAR(200) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL,
    prefix VARCHAR(400) CHARACTER SET utf8mb4 COLLATE utf8mb4_bin NOT NULL,
    PRIMARY KEY (volume_id, channel),
    UNIQUE KEY asset_volume_prefix_path (volume_id, prefix),
    FOREIGN KEY (volume_id) REFERENCES asset_volume (id)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4;
)sql";

/// Version 4 for PostgreSQL.
constexpr std::string_view postgresql_v4 = R"sql(
CREATE TABLE asset_volume (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name VARCHAR(200) NOT NULL UNIQUE,
    purposes BIGINT NOT NULL DEFAULT 1,
    min_copies INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE asset_volume_member (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id)
);
CREATE INDEX asset_volume_member_volume ON asset_volume_member (volume_id);

CREATE TABLE asset_volume_prefix (
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id),
    channel VARCHAR(200) NOT NULL,
    prefix VARCHAR(400) NOT NULL,
    PRIMARY KEY (volume_id, channel),
    CONSTRAINT asset_volume_prefix_path UNIQUE (volume_id, prefix)
);
)sql";

/// Version 4 for SQL Server.
constexpr std::string_view sqlserver_v4 = R"sql(
CREATE TABLE asset_volume (
    id BIGINT IDENTITY(1,1) PRIMARY KEY,
    uuid VARCHAR(36) COLLATE Latin1_General_BIN2 NOT NULL,
    name NVARCHAR(200) COLLATE Latin1_General_BIN2 NOT NULL,
    purposes BIGINT NOT NULL DEFAULT 1,
    min_copies INT NOT NULL DEFAULT 0,
    CONSTRAINT asset_volume_uuid UNIQUE (uuid),
    CONSTRAINT asset_volume_name UNIQUE (name)
);

CREATE TABLE asset_volume_member (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id)
);
CREATE INDEX asset_volume_member_volume ON asset_volume_member (volume_id);

CREATE TABLE asset_volume_prefix (
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id),
    channel NVARCHAR(200) COLLATE Latin1_General_BIN2 NOT NULL,
    prefix NVARCHAR(400) COLLATE Latin1_General_BIN2 NOT NULL,
    PRIMARY KEY (volume_id, channel),
    CONSTRAINT asset_volume_prefix_path UNIQUE (volume_id, prefix)
);
)sql";

/// Version 4 for Firebird.
constexpr std::string_view firebird_v4 = R"sql(
CREATE TABLE asset_volume (
    id BIGINT GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
    uuid VARCHAR(36) NOT NULL UNIQUE,
    name VARCHAR(200) NOT NULL UNIQUE,
    purposes BIGINT DEFAULT 1 NOT NULL,
    min_copies INTEGER DEFAULT 0 NOT NULL
);

CREATE TABLE asset_volume_member (
    storage_id BIGINT NOT NULL PRIMARY KEY REFERENCES asset_storage (id),
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id)
);
CREATE INDEX asset_volume_member_volume ON asset_volume_member (volume_id);

CREATE TABLE asset_volume_prefix (
    volume_id BIGINT NOT NULL REFERENCES asset_volume (id),
    channel VARCHAR(200) NOT NULL,
    prefix VARCHAR(400) NOT NULL,
    PRIMARY KEY (volume_id, channel),
    CONSTRAINT asset_volume_prefix_path UNIQUE (volume_id, prefix)
);
)sql";

/// The description of version 1.
constexpr std::string_view v1_text = "hosts, storages, mounts, assets, files and replicas";

/// The description of version 2.
constexpr std::string_view v2_text = "links of library tracks to assets";

/// The description of version 3.
constexpr std::string_view v3_text = "the locations of object storages";

/// The description of version 4.
constexpr std::string_view v4_text = "volumes, their members and their channel prefixes";

constexpr db::Migration sqlite_steps[] = {
    {1, v1_text, sqlite_v1}, {2, v2_text, sqlite_v2}, {3, v3_text, sqlite_v3}, {4, v4_text, sqlite_v4}};
constexpr db::Migration mysql_steps[] = {
    {1, v1_text, mysql_v1}, {2, v2_text, mysql_v2}, {3, v3_text, mysql_v3}, {4, v4_text, mysql_v4}};
constexpr db::Migration postgresql_steps[] = {
    {1, v1_text, postgresql_v1}, {2, v2_text, postgresql_v2}, {3, v3_text, postgresql_v3}, {4, v4_text, postgresql_v4}};
constexpr db::Migration sqlserver_steps[] = {
    {1, v1_text, sqlserver_v1}, {2, v2_text, sqlserver_v2}, {3, v3_text, sqlserver_v3}, {4, v4_text, sqlserver_v4}};
constexpr db::Migration firebird_steps[] = {
    {1, v1_text, firebird_v1}, {2, v2_text, firebird_v2}, {3, v3_text, firebird_v3}, {4, v4_text, firebird_v4}};

}  // namespace

/// Gives the steps of the back end.
std::span<const db::Migration> schema_of(db::Backend backend) noexcept {
    switch (backend) {
        case db::Backend::mysql: return mysql_steps;
        case db::Backend::postgresql: return postgresql_steps;
        case db::Backend::sqlserver: return sqlserver_steps;
        case db::Backend::firebird: return firebird_steps;
        case db::Backend::sqlite: break;
    }
    return sqlite_steps;
}

}  // namespace dc::assets::detail

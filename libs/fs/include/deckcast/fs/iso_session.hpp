// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Multisession discs: put the files and folders of the last session into a builder, so that a new
/// session keeps them. The new session refers to the old blocks; only the new files take space.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

namespace dc::fs {

/// What import_session added.
struct SessionImport {
    u64 files{0};     ///< The files of the earlier session in the builder.
    u64 folders{0};   ///< The folders of the earlier session in the builder.
    u64 replaced{0};  ///< The files of the earlier session that the builder had already: the new file stays.
    u64 bytes{0};     ///< The bytes of the files of the earlier session in the builder.
};

/// Adds each folder and file of an open volume to the builder, with its date and its hidden flag.
/// A file gets its extents on the disc and no reader (IsoBuilder::add_existing_file). Add the new
/// files before the import: a file that the builder has already replaces the old one. The volume
/// uses its Joliet names when it has them, so open it with prefer_joliet. It fails for a damaged
/// folder and for an entry that the builder refuses.
[[nodiscard]] Result<SessionImport> import_session(IsoVolume& volume, IsoBuilder& builder);

}  // namespace dc::fs

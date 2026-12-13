// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso_session.hpp>

#include <string>

namespace dc::fs {

/// Walks the volume. A folder is added (a folder that is there already only gets the date). A file is added with
/// its extents; a conflict means that the builder has a new file with that path.
Result<SessionImport> import_session(IsoVolume& volume, IsoBuilder& builder) {
    SessionImport out;
    Result<void> failed;
    auto walked = volume.walk([&](const std::string& path, const Entry& entry) {
        if (entry.folder) {
            if (auto ok = builder.add_folder(path, entry.modified, entry.hidden); !ok.ok()) {
                failed = ok.error();
                return false;
            }
            ++out.folders;
            return true;
        }
        auto ok = builder.add_existing_file(path, entry.size, entry.modified, entry.extents, entry.hidden);
        if (!ok.ok()) {
            if (ok.error().code == ErrorCode::conflict) {
                ++out.replaced;
                return true;
            }
            failed = ok.error();
            return false;
        }
        ++out.files;
        out.bytes += entry.size;
        return true;
    });
    if (!walked.ok()) {
        return walked.error();
    }
    if (!failed.ok()) {
        return failed.error();
    }
    if (volume.damaged()) {
        return Error{ErrorCode::parse, "A folder of the earlier session is damaged."};
    }
    return out;
}

}  // namespace dc::fs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/output_files.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

namespace dc {

namespace {

/// Fails with conflict when a file exists that the task must not replace.
/// @param file       The final path of the file.
/// @param overwrite  The task can replace the file.
Result<void> check_free(const std::filesystem::path& file, bool overwrite) {
    std::error_code ignored;
    if (!overwrite && std::filesystem::exists(file, ignored)) {
        return fail(ErrorCode::conflict, path_to_utf8(file) + " exists. Select another name, or replace it");
    }
    return {};
}

}  // namespace

/// Removes the files that were not committed.
OutputFiles::~OutputFiles() {
    discard();
}

/// Checks the name, then keeps the final path and the temporary path.
Result<std::filesystem::path> OutputFiles::add(const std::filesystem::path& file, bool overwrite) {
    if (std::any_of(files_.begin(), files_.end(), [&file](const Entry& e) { return e.file == file; })) {
        return fail(ErrorCode::invalid_argument, "The output has the file " + path_to_utf8(file) + " two times");
    }
    if (auto free = check_free(file, overwrite); !free.ok()) {
        return free.error();
    }
    auto part = file;
    part += ".part";
    files_.push_back({file, part, overwrite});
    return part;
}

/// Checks all the names first, then renames the files.
Result<void> OutputFiles::commit() {
    for (const auto& entry : files_) {
        if (auto free = check_free(entry.file, entry.overwrite); !free.ok()) {
            discard();
            return free;
        }
    }
    for (const auto& entry : files_) {
        std::error_code error;
        std::filesystem::rename(entry.part, entry.file, error);
        if (error) {
            auto failure = fail(ErrorCode::io, "Cannot write " + path_to_utf8(entry.file) + ": " + error.message());
            discard();
            return failure;
        }
    }
    files_.clear();
    return {};
}

/// Removes each temporary file and ignores the errors.
void OutputFiles::discard() noexcept {
    // A file that has its final name has no temporary file, so its remove does nothing.
    for (const auto& entry : files_) {
        std::error_code ignored;
        std::filesystem::remove(entry.part, ignored);
    }
    files_.clear();
}

}  // namespace dc

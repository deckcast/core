// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The output files of a long task. The task writes each file under a temporary name. The files get their names only
/// when all the work is complete, so a failure or a cancel leaves no partial file.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <vector>

namespace dc {

/// Keeps the temporary files of a task until commit(). The destructor removes the files that were not committed.
/// Close each file before commit() and discard(): Windows does not rename or remove an open file.
class OutputFiles {
public:
    /// Makes an empty set.
    OutputFiles() = default;
    /// Removes the temporary files that were not committed.
    ~OutputFiles();

    OutputFiles(const OutputFiles&) = delete;
    OutputFiles& operator=(const OutputFiles&) = delete;
    OutputFiles(OutputFiles&&) = delete;
    OutputFiles& operator=(OutputFiles&&) = delete;

    /// Adds an output file and gives the temporary path to write: the path of the file with ".part" at the end. It
    /// does not make the file.
    /// @param file       The path that the file gets in commit().
    /// @param overwrite  Lets commit() replace a file that exists.
    /// It fails with conflict when the file exists and overwrite is false, and with invalid_argument for a path that
    /// is in the set.
    [[nodiscard]] Result<std::filesystem::path> add(const std::filesystem::path& file, bool overwrite = false);

    /// Gives each temporary file its name, in the order of add(). It first checks all the names, so a file that
    /// appeared during the work stops the commit before the first rename. It fails with conflict for such a file, and
    /// with io when a rename fails. After a failure the remaining temporary files are removed; the files that have
    /// their names stay.
    [[nodiscard]] Result<void> commit();

    /// Removes the temporary files and empties the set.
    void discard() noexcept;

    /// Gives the number of files that wait for commit().
    [[nodiscard]] usize size() const noexcept { return files_.size(); }

private:
    /// One output file.
    struct Entry {
        std::filesystem::path file;  ///< The path after commit().
        std::filesystem::path part;  ///< The temporary path.
        bool overwrite{false};       ///< commit() can replace a file that exists.
    };

    std::vector<Entry> files_;
};

}  // namespace dc

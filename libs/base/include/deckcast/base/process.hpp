// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Runs a program of the system (chkdsk, diskpart, pkexec, udevadm) and collects what it writes.

#include <deckcast/base/result.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc {

/// The result of run_process().
struct ProcessResult {
    int exit_code{0};    ///< The exit code of the program.
    std::string output;  ///< What the program wrote to its output and its error output, in UTF-8.
};

/// Runs a program with its arguments (argv[0] is the program: a full path, or a name that the system finds in
/// PATH), gives it the input, waits for its end, and gives its exit code and all its output. On Windows the output
/// of a console program is converted from the OEM code page. It fails with invalid_argument for an empty argv and
/// with io when the program does not start (it fails with unsupported for a program that needs administrator rights
/// on Windows). An exit code that is not 0 is not a failure.
[[nodiscard]] Result<ProcessResult> run_process(const std::vector<std::string>& argv, std::string_view input = {});

/// The type of run_process(), so that a caller can give a fake runner to a test.
using ProcessRunner =
    std::function<Result<ProcessResult>(const std::vector<std::string>& argv, std::string_view input)>;

}  // namespace dc

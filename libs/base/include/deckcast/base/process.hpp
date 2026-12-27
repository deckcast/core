// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Runs a program of the system (chkdsk, diskpart, pkexec, udevadm) and collects what it writes. Also gives the path of
/// this program, and puts a path in quotes for the files that start a program.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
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

/// Tells if the process has administrator rights: an elevated token on Windows, the effective user root on the
/// other systems.
[[nodiscard]] bool process_is_elevated() noexcept;

/// What restart_elevated() did.
enum class ElevatedStart : u8 {
    started,   ///< A new process with administrator rights started. The caller stops.
    declined,  ///< The user said no in the prompt. The caller goes on without the rights.
};

/// Starts this program again with administrator rights and the arguments: Windows shows the UAC prompt. It does not
/// wait for the new process. The other systems fail with unsupported: they ask for the rights of each step (pkexec on
/// Linux), because a window program must not run as root.
[[nodiscard]] Result<ElevatedStart> restart_elevated(const std::vector<std::string>& args);

/// Gives the path of the program file that runs now, or an empty path when the system does not tell it.
[[nodiscard]] std::filesystem::path current_program();

/// Gives the name of the computer for people: COMPUTERNAME, HOSTNAME, /etc/hostname, or "host".
[[nodiscard]] std::string computer_name();

/// Gives a text in single quotes for a POSIX shell.
[[nodiscard]] std::string shell_quote(std::string_view text);

/// Gives a program path for the Exec key of a desktop entry (Linux and the BSDs), in double quotes and with the escapes
/// of the Desktop Entry Specification.
[[nodiscard]] std::string desktop_exec_quote(std::string_view text);

/// The type of run_process(), so that a caller can give a fake runner to a test.
using ProcessRunner =
    std::function<Result<ProcessResult>(const std::vector<std::string>& argv, std::string_view input)>;

}  // namespace dc

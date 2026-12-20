// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The finding of a forensic report: the partition report (partition_report.hpp) and the consistency check of a
/// volume (volume_check.hpp) use it. A finding has a level, a short stable code for a program, a sentence for a
/// person and the byte offset that it is about.

#include <deckcast/base/types.hpp>

#include <string>

namespace dc::fs {

/// How serious a finding is.
enum class FindingLevel : u8 {
    info,     ///< A fact to know, for example a partition that is not aligned to 1 MiB.
    warning,  ///< A sign of a change or of a hidden volume, for example a volume in the free space.
    problem,  ///< Damage, for example a GPT header with a bad CRC-32 or two partitions that overlap.
};

/// Gives the name of a level: "info", "warning" or "problem".
[[nodiscard]] const char* to_string(FindingLevel level) noexcept;

/// One finding of a report.
struct Finding {
    FindingLevel level{FindingLevel::info};  ///< How serious it is.
    std::string code;                        ///< A short stable key, for example "gpt-backup-crc".
    std::string text;                        ///< The sentence for a person.
    u64 offset{0};                           ///< The byte offset on the disk or the volume that the finding is about.
};

}  // namespace dc::fs

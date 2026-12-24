// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An open file as a data source for the disc writers.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>

#include <fstream>
#include <span>

namespace dc::disc_jobs {

/// Gives the bytes of an open file, in order, as the source of a writer. It fails with io when the file ends.
/// @param in         The open file. It must live longer than the source.
/// @param too_short  The error text. It must live longer than the source.
[[nodiscard]] inline cd::BurnSource file_stream(std::ifstream& in, const char* too_short) {
    return [&in, too_short](std::span<u8> out) -> Result<void> {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, too_short);
        }
        return {};
    };
}

}  // namespace dc::disc_jobs

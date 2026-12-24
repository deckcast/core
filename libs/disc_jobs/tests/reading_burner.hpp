// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The emulated CD writer of core with READ CD, for the tests that write a disc and verify it.

#include <deckcast/cd/drive.hpp>

#include <cstring>
#include <memory>
#include <utility>

#include "emulated_burner.hpp"

namespace dc::disc_jobs::test {

/// The emulated writer with READ CD: it reads the sectors that were written. It makes a burn test that
/// also verifies.
class ReadingBurner final : public cd::ScsiTransport {
public:
    /// Makes the transport of a writer with a shared state.
    explicit ReadingBurner(std::shared_ptr<cd::test::BurnerState> state) : state_(state), inner_(std::move(state)) {}

    /// Answers READ CD from the written sectors, and passes the other commands to the writer.
    Result<cd::ScsiStatus> execute(const cd::Cdb& cdb, std::span<u8> data, cd::DataDirection direction,
                                   std::chrono::milliseconds timeout) override {
        if (cdb.bytes[0] != 0xBE) {
            return inner_.execute(cdb, data, direction, timeout);
        }
        const s32 lba = cd::test::cdb_lba(cdb);
        const u32 count = (u32{cdb.bytes[6]} << 16U) | (u32{cdb.bytes[7]} << 8U) | cdb.bytes[8];
        for (u32 i = 0; i < count; ++i) {
            auto it = state_->sectors.find(lba + static_cast<s32>(i));
            if (it == state_->sectors.end()) {
                return cd::test::check(5, 0x21, 0x00);
            }
            std::memcpy(data.data() + usize{i} * 2352, it->second.data(), 2352);
        }
        return cd::ScsiStatus{};
    }

private:
    std::shared_ptr<cd::test::BurnerState> state_;
    cd::test::EmulatedBurner inner_;
};

}  // namespace dc::disc_jobs::test

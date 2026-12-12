// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "iso_builder.hpp"

namespace dc::fs {
namespace {

/// A repeatable random sequence (xorshift64*), so that a failure repeats with the same seed.
class Random {
public:
    /// Starts the sequence from a seed that is not 0.
    explicit Random(std::uint64_t seed) : state_(seed == 0 ? 1 : seed) {}

    /// Gives the next number.
    std::uint64_t next() {
        state_ ^= state_ >> 12U;
        state_ ^= state_ << 25U;
        state_ ^= state_ >> 27U;
        return state_ * 2685821657736338717ULL;
    }

    /// Gives a number from 0 to n - 1. n must not be 0.
    std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }

private:
    std::uint64_t state_;
};

/// Changes random bytes of the descriptors and the folders of a valid image many times. The reader
/// must give a result or an error each time, and must not crash, loop or read out of bounds.
TEST(Iso9660Fuzz, SurvivesDamagedImages) {
    std::vector<test::TestFile> files;
    files.push_back({"", "A.TXT;1", u"a.txt", std::vector<std::uint8_t>(3000, 1), 0, false});
    files.push_back({"", "B.BIN;1", u"b.bin", std::vector<std::uint8_t>(5000, 2), 2048, false});
    files.push_back({"SUB", "C.TXT;1", u"c.txt", std::vector<std::uint8_t>(10, 3), 0, false});
    const auto image = test::build_iso({{"SUB", u"sub"}}, files);
    Random random(0x5EED);
    for (int round = 0; round < 3000; ++round) {
        auto damaged = image;
        const int changes = 1 + static_cast<int>(random.below(8));
        for (int c = 0; c < changes; ++c) {
            // Most changes go to the descriptors and the folders (blocks 16 to 22).
            const std::size_t at = 16 * 2048 + random.below(7 * 2048);
            damaged[at] = static_cast<std::uint8_t>(random.next());
        }
        MemorySource source(damaged, 2048);
        IsoOptions options;
        options.limits.max_folder_bytes = 1 << 20;
        auto volume = open_iso9660(source, options);
        if (!volume.ok()) {
            continue;
        }
        int visits = 0;
        std::vector<std::uint8_t> buffer(4096);
        (void)volume.value().walk([&](const std::string&, const Entry& e) {
            if (!e.folder) {
                (void)volume.value().read(e, 0, buffer);
            }
            return ++visits < 100000;
        });
        EXPECT_LT(visits, 100000);
    }
}

}  // namespace
}  // namespace dc::fs

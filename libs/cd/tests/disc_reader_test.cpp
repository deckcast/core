// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

namespace dc::cd {
namespace {

/// A drive that keeps the commands and fills each read with the value 0x5A.
class RecordingTransport final : public ScsiTransport {
public:
    /// Makes a transport that adds its commands to a list.
    explicit RecordingTransport(std::vector<Cdb>& commands) : commands_(commands) {}

    /// Keeps the command and answers it with success.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                               std::chrono::milliseconds /*timeout*/) override {
        commands_.push_back(cdb);
        if (direction == DataDirection::from_device) {
            std::fill(data.begin(), data.end(), u8{0x5A});
        }
        return ScsiStatus{};
    }

private:
    std::vector<Cdb>& commands_;
};

/// Gives a big-endian value of n bytes of a command.
u32 field(const Cdb& cdb, usize at, usize n) {
    u32 value = 0;
    for (usize i = 0; i < n; ++i) {
        value = (value << 8U) | cdb.bytes[at + i];
    }
    return value;
}

/// A reader that can read only raw sectors, with a clock that moves one second for each read.
class RawOnlyReader final : public DiscReader {
public:
    /// Fails for sector 13, and gives the other sectors.
    Result<void> read_raw(s32 lba, u32 /*count*/, SubchannelMode /*subchannel*/, std::span<u8> /*out*/) override {
        now_ += 1.0;
        return lba == 13 ? Result<void>(fail(ErrorCode::io, "Unrecovered read error")) : Result<void>{};
    }

    /// Gives the emulated time.
    [[nodiscard]] f64 clock() const override { return now_; }

private:
    f64 now_{0.0};
};

/// The reads that a reader does not have fail with unsupported, and the other functions do nothing.
TEST(DiscReader, MissingReadsAreUnsupported) {
    DiscReader reader;
    std::vector<u8> out(sector_bytes);
    EXPECT_EQ(reader.read(0, 1, out, {}).error().code, ErrorCode::unsupported);
    EXPECT_EQ(reader.read_raw(0, 1, SubchannelMode::none, out).error().code, ErrorCode::unsupported);
    EXPECT_EQ(reader.read_data(0, 1, out).error().code, ErrorCode::unsupported);
    EXPECT_FALSE(reader.has_c2());
    reader.defeat_cache(0, 10);
    reader.defeat_raw_cache(0, 10);
    reader.set_dpm_speed(true);
    const f64 first = reader.clock();
    EXPECT_GE(reader.clock(), first);
}

/// A raw sector has 96 more bytes with the sub-channel.
TEST(DiscReader, RawSectorSize) {
    EXPECT_EQ(raw_read_size(SubchannelMode::none), 2352U);
    EXPECT_EQ(raw_read_size(SubchannelMode::raw), 2448U);
    EXPECT_EQ(raw_read_size(SubchannelMode::rw), 2448U);
}

/// A data read of a drive uses READ (10) commands of at most 32 sectors.
TEST(DiscReader, DriveReadsDataInParts) {
    std::vector<Cdb> commands;
    Drive drive(std::make_unique<RecordingTransport>(commands));
    DriveReader reader(drive);
    std::vector<u8> out(70 * data_sector_bytes);
    ASSERT_TRUE(reader.read_data(100, 70, out).ok());
    ASSERT_EQ(commands.size(), 3U);
    const std::vector<std::pair<u32, u32>> expected{{100, 32}, {132, 32}, {164, 6}};
    for (usize i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(commands[i].bytes[0], 0x28);
        EXPECT_EQ(field(commands[i], 2, 4), expected[i].first);
        EXPECT_EQ(field(commands[i], 7, 2), expected[i].second);
    }
    EXPECT_TRUE(std::all_of(out.begin(), out.end(), [](u8 b) { return b == 0x5A; }));
    EXPECT_EQ(reader.read_data(0, 71, out).error().code, ErrorCode::invalid_argument);
}

/// The cache defeat of raw reads goes to a sector that is far away, also near the ends of the disc.
TEST(DiscReader, DriveDefeatsTheRawCache) {
    std::vector<Cdb> commands;
    Drive drive(std::make_unique<RecordingTransport>(commands));
    DriveReader reader(drive);
    reader.defeat_raw_cache(100, 5000);   // Forward.
    reader.defeat_raw_cache(4500, 5000);  // Backward.
    reader.defeat_raw_cache(100, 1000);   // A short disc: its end.
    reader.defeat_raw_cache(900, 1000);   // A short disc: its start.
    ASSERT_EQ(commands.size(), 4U);
    const std::vector<u32> expected{2100, 2500, 999, 0};
    for (usize i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(commands[i].bytes[0], 0xBE);
        EXPECT_EQ(field(commands[i], 2, 4), expected[i]);
    }
}

/// The probe gives the time after the read, and the error of a read that fails.
TEST(DiscReader, DpmProbeStampsTheEndOfTheRead) {
    RawOnlyReader reader;
    ReaderDpmProbe probe(reader);
    EXPECT_DOUBLE_EQ(probe.timed_read(5).value(), 1.0);
    EXPECT_DOUBLE_EQ(probe.timed_read(6).value(), 2.0);
    EXPECT_EQ(probe.timed_read(13).error().code, ErrorCode::io);
}

}  // namespace
}  // namespace dc::cd

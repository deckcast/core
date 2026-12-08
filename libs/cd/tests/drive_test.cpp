// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"
#include "emulated_disc.hpp"

#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/ripper.hpp>

#include <gtest/gtest.h>

#include <cstring>

namespace dc::cd {
namespace {

using test::EmulatedDisc;

/// A drive that answers MMC commands from an emulated disc.
class FakeTransport final : public ScsiTransport {
public:
    /// Makes a drive with a disc. Without has_disc, the drive reports no medium.
    FakeTransport(EmulatedDisc& disc, bool has_disc) : disc_(disc), has_disc_(has_disc) {}

    /// Answers one command.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<std::uint8_t> data, DataDirection direction,
                               std::chrono::milliseconds timeout) override {
        commands.push_back(cdb);
        directions.push_back(direction);
        EXPECT_GT(timeout.count(), 0);
        const std::uint8_t op = cdb.bytes[0];
        if (op == 0x12) {
            std::vector<std::uint8_t> inquiry(36, ' ');
            inquiry[0] = 0x05;
            std::memcpy(&inquiry[8], "EMULATE ", 8);
            std::memcpy(&inquiry[16], "TEST DRIVE      ", 16);
            std::memcpy(&inquiry[32], "0001", 4);
            std::memcpy(data.data(), inquiry.data(), std::min(data.size(), inquiry.size()));
            return ScsiStatus{};
        }
        if (!has_disc_) {
            return check(2, 0x3A);  // Not ready: medium not present.
        }
        if (op == 0x00 || op == 0xBB) {
            return ScsiStatus{};
        }
        if (op == 0x43) {
            const int format = cdb.bytes[2] & 0x0F;
            std::vector<std::uint8_t> response;
            if (format == 0) {
                std::vector<std::int32_t> lbas;
                for (const auto& t : disc_.toc.tracks) {
                    lbas.push_back(t.lba);
                }
                response = test::toc_response(lbas, disc_.toc.leadout);
            } else {
                return check(5, 0x24);  // Illegal request: this drive has no full TOC or CD-TEXT.
            }
            std::memcpy(data.data(), response.data(), std::min(data.size(), response.size()));
            return ScsiStatus{};
        }
        if (op == 0xBE) {
            const auto lba =
                static_cast<std::int32_t>((std::uint32_t{cdb.bytes[2]} << 24U) | (std::uint32_t{cdb.bytes[3]} << 16U) |
                                          (std::uint32_t{cdb.bytes[4]} << 8U) | cdb.bytes[5]);
            const std::uint32_t count =
                (std::uint32_t{cdb.bytes[6]} << 16U) | (std::uint32_t{cdb.bytes[7]} << 8U) | cdb.bytes[8];
            const bool c2 = (cdb.bytes[9] & 0x02U) != 0;
            const std::size_t size = c2 ? 2352 + 294 : 2352;
            for (std::uint32_t i = 0; i < count; ++i) {
                auto sector = data.subspan(i * size, size);
                auto c2_part = c2 ? sector.subspan(2352, 294) : std::span<std::uint8_t>{};
                if (!disc_.read_sector(lba + static_cast<std::int32_t>(i), sector.first(2352), c2_part)) {
                    return check(3, 0x11);  // Medium error: unrecovered read error.
                }
            }
            return ScsiStatus{};
        }
        return check(5, 0x20);  // Illegal request: invalid command.
    }

    std::vector<Cdb> commands;              ///< The commands, in order.
    std::vector<DataDirection> directions;  ///< The data direction of each command.

private:
    /// Gives a CHECK CONDITION status with sense data.
    static ScsiStatus check(int key, int asc) {
        ScsiStatus status;
        status.status = 2;
        status.sense.key = key;
        status.sense.asc = asc;
        return status;
    }

    EmulatedDisc& disc_;
    bool has_disc_;
};

/// The drive gives its identity and reads the TOC; a drive without full TOC support falls back to format 0.
TEST(Drive, ReadsIdentityAndToc) {
    EmulatedDisc disc({0, 100, 250}, 370);
    auto transport = std::make_unique<FakeTransport>(disc, true);
    FakeTransport* fake = transport.get();
    Drive drive(std::move(transport));
    const auto id = drive.identity();
    ASSERT_TRUE(id.ok());
    EXPECT_EQ(id.value().vendor, "EMULATE");
    EXPECT_EQ(id.value().revision, "0001");
    EXPECT_TRUE(drive.ready().ok());
    const auto toc = drive.read_best_toc();
    ASSERT_TRUE(toc.ok()) << toc.error().message;
    EXPECT_EQ(toc.value().tracks.size(), 3U);
    EXPECT_EQ(toc.value().leadout, 370);
    EXPECT_EQ(fake->directions.back(), DataDirection::from_device);
    EXPECT_EQ(drive.read_full_toc().error().code, ErrorCode::unsupported);
    EXPECT_EQ(drive.read_cd_text().error().code, ErrorCode::not_found);
    EXPECT_TRUE(drive.set_speed(0xFFFF).ok());
    EXPECT_EQ(fake->commands.back().bytes[0], 0xBB);
}

/// A drive without a disc reports not_found.
TEST(Drive, ReportsNoDisc) {
    EmulatedDisc disc({0}, 100);
    Drive drive(std::make_unique<FakeTransport>(disc, false));
    const auto ready = drive.ready();
    ASSERT_FALSE(ready.ok());
    EXPECT_EQ(ready.error().code, ErrorCode::not_found);
    EXPECT_NE(ready.error().message.find("not ready"), std::string::npos);
}

/// READ CD gives the audio; a medium error is an io failure with the sense in the message.
TEST(Drive, ReadsAudio) {
    EmulatedDisc disc({0}, 100);
    disc.faults[50] = test::SectorFault{0, false, false, 1};
    Drive drive(std::make_unique<FakeTransport>(disc, true));
    std::vector<std::uint8_t> audio(2 * 2352);
    ASSERT_TRUE(drive.read_audio(10, 2, C2Mode::none, SubchannelMode::none, audio).ok());
    EXPECT_EQ(audio, disc.bytes(10LL * 2352, 2LL * 2352));
    const auto failed = drive.read_audio(50, 1, C2Mode::none, SubchannelMode::none, audio);
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, ErrorCode::io);
    EXPECT_NE(failed.error().message.find("medium error"), std::string::npos);
    EXPECT_FALSE(drive.read_audio(0, 3, C2Mode::none, SubchannelMode::none, audio).ok());  // Buffer too small.
}

/// DriveSectorReader splits the audio and the C2 pointers, and defeats the cache with a far read.
TEST(Drive, SectorReaderSplitsC2AndDefeatsTheCache) {
    EmulatedDisc disc({0}, 5000);
    disc.faults[7] = test::SectorFault{1, true, false, 0};
    auto transport = std::make_unique<FakeTransport>(disc, true);
    FakeTransport* fake = transport.get();
    Drive drive(std::move(transport));
    DriveSectorReader reader(drive, true);
    EXPECT_TRUE(reader.has_c2());
    std::vector<std::uint8_t> audio(3 * 2352);
    std::vector<std::uint8_t> c2(3 * 294);
    ASSERT_TRUE(reader.read(6, 3, audio, c2).ok());
    EXPECT_EQ(fake->commands.back().bytes[9], 0x12);  // User data and C2 pointers.
    EXPECT_EQ(std::vector<std::uint8_t>(audio.begin(), audio.begin() + 2352), disc.bytes(6LL * 2352, 2352));
    EXPECT_EQ(c2[0], 0);
    EXPECT_EQ(c2[294 + 12], 0xFF);  // The C2 error of sector 7.
    reader.defeat_cache(100, 5000);
    EXPECT_EQ(disc.reads[2100], 1);
    reader.defeat_cache(4500, 5000);
    EXPECT_EQ(disc.reads[2500], 1);
}

/// A rip through a Drive gives the same audio as the disc.
TEST(Drive, RipsThroughTheDrive) {
    EmulatedDisc disc({0, 40}, 90);
    Drive drive(std::make_unique<FakeTransport>(disc, true));
    DriveSectorReader reader(drive, true);
    const auto toc = drive.read_toc();
    ASSERT_TRUE(toc.ok());
    std::vector<std::uint8_t> audio;
    const auto rip =
        rip_track(reader, toc.value(), 1, RipOptions{}, [&](std::span<const std::uint8_t> part) -> Result<void> {
            audio.insert(audio.end(), part.begin(), part.end());
            return {};
        });
    ASSERT_TRUE(rip.ok()) << rip.error().message;
    EXPECT_EQ(audio, disc.bytes(40LL * 2352, 50LL * 2352));
}

/// Opening a device that does not exist fails; listing drives does not fail.
TEST(Drive, OpenMissingDevice) {
#if defined(_WIN32)
    const auto opened = Drive::open("?:");
#else
    const auto opened = Drive::open("/dev/deckcast-no-such-drive");
#endif
    ASSERT_FALSE(opened.ok());
    const auto code = opened.error().code;
    EXPECT_TRUE(code == ErrorCode::not_found || code == ErrorCode::unsupported || code == ErrorCode::invalid_argument);
    (void)list_cd_drives();
}

#if defined(__APPLE__)
/// Checks the macOS device names: a bad IOKit name, an unknown registry entry and an unknown disk.
TEST(Drive, MacDeviceNames) {
    const auto bad = Drive::open("iokit:zz");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::invalid_argument);
    const auto unknown_entry = Drive::open("iokit:0x7fffffffffffffff");
    ASSERT_FALSE(unknown_entry.ok());
    EXPECT_EQ(unknown_entry.error().code, ErrorCode::not_found);
    const auto unknown_disk = Drive::open("/dev/rdisk987");
    ASSERT_FALSE(unknown_disk.ok());
    EXPECT_EQ(unknown_disk.error().code, ErrorCode::not_found);
    for (const auto& name : list_cd_drives()) {
        EXPECT_EQ(name.rfind("iokit:0x", 0), 0U) << name;
    }
}
#endif

}  // namespace
}  // namespace dc::cd

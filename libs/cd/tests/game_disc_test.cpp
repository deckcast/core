// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/dvd_frame.hpp>
#include <deckcast/cd/game_disc.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "nintendo_frames.hpp"

namespace dc::cd {
namespace {

using endian::be16;
using endian::be32;
using endian::put_be32;
using test::nintendo_block;

/// Gives the data of a sector of the emulated discs: each byte depends on the sector and on its place.
std::vector<u8> sector_data(s32 lba) {
    std::vector<u8> out(2048);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(static_cast<usize>(lba) * 7 + i * 3 + (i >> 8U));
    }
    return out;
}

/// Gives a refused command.
ScsiStatus refused(int key, int asc) {
    ScsiStatus status;
    status.status = 2;
    status.sense = {key, asc, 0};
    return status;
}

/// The parts that the two emulated drives share: INQUIRY and GET CONFIGURATION, and a count of all commands.
class EmulatedGameDrive : public ScsiTransport {
public:
    /// The state of the drive, which stays after the drive closes.
    struct State {
        std::string name{"TSSTcorpDVD-ROM SH-D163A"};  ///< The vendor (8 letters) and the product.
        u16 profile{profile::dvd_rom};                 ///< The profile of the disc.
        int vendor_commands{0};                        ///< The number of vendor commands.
    };

    /// Makes a drive with a state.
    explicit EmulatedGameDrive(State& state) : common_(state) {}

    /// Answers the shared commands and gives the others to the subclass.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<u8> data, DataDirection /*direction*/,
                               std::chrono::milliseconds /*timeout*/) override {
        std::fill(data.begin(), data.end(), u8{0});
        if (cdb.bytes[0] == 0x12) {
            data[0] = 5;
            std::copy(common_.name.begin(), common_.name.end(), data.begin() + 8);
            return ScsiStatus{};
        }
        if (cdb.bytes[0] == 0x46) {
            data[6] = static_cast<u8>(common_.profile >> 8U);
            data[7] = static_cast<u8>(common_.profile);
            return ScsiStatus{};
        }
        if (cdb.bytes[0] == 0xFF || cdb.bytes[0] == 0xE7) {
            ++common_.vendor_commands;
        }
        return answer(cdb, data);
    }

protected:
    /// Answers a command of the drive.
    virtual ScsiStatus answer(const Cdb& cdb, std::span<u8> data) = 0;

private:
    State& common_;
};

/// The state of an emulated Kreon drive.
struct KreonDriveState : EmulatedGameDrive::State {
    bool kreon{true};              ///< The drive has the Kreon firmware.
    bool little{false};            ///< The feature list has the low byte first.
    int lock{0};                   ///< The lock state.
    s32 video{1000};               ///< The sectors of the video part.
    s32 whole{50000};              ///< The sectors of the disc.
    std::vector<u8> security;      ///< The security sector, or nothing when the drive refuses it.
    int attentions{0};             ///< The unit attentions after the next change of the lock state.
    std::vector<SectorRange> bad;  ///< The sectors that cannot be read.
    int bad_reads{0};              ///< The number of reads of these sectors.
};

/// A TSSTcorp drive with the Kreon firmware and an Xbox disc.
class KreonDrive final : public EmulatedGameDrive {
public:
    /// Makes a drive with a state.
    explicit KreonDrive(KreonDriveState& state) : EmulatedGameDrive(state), state_(state) {}

protected:
    /// Answers the lock commands, READ CAPACITY, the security sector and READ (10).
    ScsiStatus answer(const Cdb& cdb, std::span<u8> data) override {
        const auto& b = cdb.bytes;
        const s32 size = state_.lock == 2 ? state_.whole : state_.video;
        if (b[0] == 0xFF && state_.kreon && b[1] == 8 && b[2] == 1) {
            if (b[3] == 0x10) {
                std::vector<u8> list{0xA5, 0x5A, 0x5A, 0xA5, 0x01, 0x00, 0x01, 0x01, 0xF0, 0x00, 0x00, 0x00};
                for (usize i = 0; state_.little && i < list.size(); i += 2) {
                    std::swap(list[i], list[i + 1]);
                }
                std::copy(list.begin(), list.end(), data.begin());
                return {};
            }
            if (b[3] == 0x11) {
                state_.lock = b[4];
                pending_ = state_.attentions;
                return {};
            }
        }
        if (b[0] == 0x25) {
            if (pending_ > 0) {
                --pending_;
                return refused(6, 0x28);
            }
            put_be32(data.data(), static_cast<u32>(size - 1));
            return {};
        }
        // The last two steps of the security sector fail, as on a drive that has only two.
        if (b[0] == 0xAD && b[11] == 0xC0 && !state_.security.empty() && b[10] < 5) {
            std::copy(state_.security.begin(), state_.security.end(), data.begin());
            return {};
        }
        if (b[0] == 0x28) {
            const auto lba = static_cast<s32>(be32(b, 2));
            const s32 count = be16(b, 7);
            if (lba + count > size) {
                return refused(5, 0x21);
            }
            for (s32 i = 0; i < count; ++i) {
                for (const auto& range : state_.bad) {
                    if (lba + i >= range.first && lba + i < range.end) {
                        ++state_.bad_reads;
                        return refused(3, 0x11);
                    }
                }
                const auto sector = sector_data(lba + i);
                std::copy(sector.begin(), sector.end(), data.begin() + i * 2048);
            }
            return {};
        }
        return refused(5, 0x20);
    }

private:
    KreonDriveState& state_;
    int pending_{0};
};

/// Makes a security sector.
/// @param layer_end  The last sector number of the first layer.
/// @param ranges     The entries: the index, and the first and last sector numbers.
std::vector<u8> security_sector(u32 layer_end, const std::vector<std::array<u32, 3>>& ranges) {
    std::vector<u8> out(2048);
    /// Writes a number of 24 bits.
    const auto put = [&out](usize at, u32 value) {
        out[at] = static_cast<u8>(value >> 16U);
        out[at + 1] = static_cast<u8>(value >> 8U);
        out[at + 2] = static_cast<u8>(value);
    };
    put(13, layer_end);
    out[0x660] = 23;
    for (const auto& [index, first, last] : ranges) {
        put(0x661 + index * 9 + 3, first);
        put(0x661 + index * 9 + 6, last);
    }
    return out;
}

/// The EDC agrees with the calculation one bit at a time, and the ID gives the layer and the number.
TEST(DvdFrame, EdcAndId) {
    const auto data = sector_data(5);
    EXPECT_EQ(dvd_edc(data), test::slow_edc(data));
    EXPECT_EQ(dvd_edc({}), 0U);
    const std::vector<u8> frame{0x01, 0xFC, 0x00, 0x02};
    EXPECT_TRUE(parse_dvd_frame_id(frame).layer1);
    EXPECT_EQ(parse_dvd_frame_id(frame).number, 0xFC0002U);
}

/// Decodes blocks with scramble values from the whole range, and refuses a damaged block.
TEST(DvdFrame, DecodesNintendoBlocks) {
    std::vector<u8> data;
    for (s32 i = 0; i < 16; ++i) {
        const auto sector = sector_data(i);
        data.insert(data.end(), sector.begin(), sector.end());
    }
    std::vector<u8> out(data.size());
    for (const u32 seed : {0U, 1U, 0x2AAAU, 0x4000U, 0x7FFEU, 0x7FFFU}) {
        out.assign(data.size(), 0);
        ASSERT_TRUE(decode_nintendo_block(nintendo_block(data, 0x30000, false, seed), out)) << seed;
        EXPECT_EQ(out, data) << seed;
    }
    const auto frames = nintendo_block(data, 0x30000, false, 0x1234);
    for (const usize at : {usize{20}, usize{2064 * 9 + 100}, frames.size() - 1}) {
        auto bad = frames;
        bad[at] ^= 0x10U;
        EXPECT_FALSE(decode_nintendo_block(bad, out)) << at;
    }
    EXPECT_FALSE(decode_nintendo_block(std::span(frames).first(2064), out));
}

/// Reads the ranges of an Xbox disc and of an Xbox 360 disc, on the two layers.
TEST(GameDisc, XboxSecurityRanges) {
    // The first layer of an Xbox disc has 1913776 sectors.
    const u32 end = 0x2033AF;
    const u32 second = (~end) & 0xFFFFFFU;  // The first sector number of the second layer.
    auto xbox = parse_xbox_security(
        security_sector(end, {{0, second + 10, second + 19}, {1, 0x30064, 0x300C7}, {16, 0x30000, 0x30001}}), 3820880);
    ASSERT_TRUE(xbox.ok()) << xbox.error().message;
    EXPECT_EQ(xbox.value().kind, GameDiscKind::xbox);
    EXPECT_EQ(xbox.value().ranges, (std::vector<SectorRange>{{100, 200}, {1913786, 1913796}}));

    auto x360 = parse_xbox_security(
        security_sector(0x20339F, {{0, 0x30064, 0x300C7}, {1, 0x30200, 0x30201}, {3, 0x30300, 0x30301}}), 3827488);
    ASSERT_TRUE(x360.ok());
    EXPECT_EQ(x360.value().kind, GameDiscKind::xbox_360);
    EXPECT_EQ(x360.value().ranges, (std::vector<SectorRange>{{100, 200}, {768, 770}}));

    // A range after the end of the disc is not used.
    auto small = parse_xbox_security(security_sector(0x238E0F, {{0, 0x30064, 0x300C7}}), 150);
    ASSERT_TRUE(small.ok());
    EXPECT_TRUE(small.value().ranges.empty());
    EXPECT_EQ(parse_xbox_security(security_sector(0, {}), 100).error().code, ErrorCode::parse);
    EXPECT_FALSE(parse_xbox_security({}, 100).ok());
}

/// Reads a whole Xbox disc: the protected sectors are zeros and the drive does not get a read for them. The drive is
/// locked after the read.
TEST(GameDisc, KreonReadsWholeDisc) {
    for (const bool little : {false, true}) {
        KreonDriveState state;
        state.little = little;
        state.attentions = 1;
        state.security = security_sector(0x2033AF, {{0, 0x30000 + 2000, 0x30000 + 2099}});
        state.bad = {{2000, 2100}};
        Drive drive(std::make_unique<KreonDrive>(state));
        {
            auto disc = open_game_disc(drive);
            ASSERT_TRUE(disc.ok()) << disc.error().message;
            ASSERT_TRUE(disc.value().has_value());
            auto& game = *disc.value();
            EXPECT_EQ(game.kind, GameDiscKind::xbox);
            EXPECT_EQ(game.sectors, 50000);
            EXPECT_EQ(game.blank, (std::vector<SectorRange>{{2000, 2100}}));
            EXPECT_TRUE(game.note.empty());
            std::vector<u8> out(200 * 2048, 0xEE);
            ASSERT_TRUE(game.reader->read_data(1950, 200, out).ok());
            for (s32 i = 0; i < 200; ++i) {
                const s32 lba = 1950 + i;
                const auto expected = lba >= 2000 && lba < 2100 ? std::vector<u8>(2048) : sector_data(lba);
                EXPECT_TRUE(std::equal(expected.begin(), expected.end(), out.begin() + i * 2048)) << lba;
            }
            ASSERT_TRUE(game.reader->read_data(2050, 1, out).ok());
            EXPECT_EQ(state.bad_reads, 0);
            EXPECT_FALSE(game.reader->read_data(0, 2, std::span(out).first(2048)).ok());
            EXPECT_EQ(state.lock, 2);
        }
        EXPECT_EQ(state.lock, 0);
    }
}

/// Gives a note when the drive refuses the security sector.
TEST(GameDisc, KreonWithoutSecuritySector) {
    KreonDriveState state;
    Drive drive(std::make_unique<KreonDrive>(state));
    auto disc = open_game_disc(drive);
    ASSERT_TRUE(disc.ok() && disc.value().has_value());
    EXPECT_TRUE(disc.value()->blank.empty());
    EXPECT_FALSE(disc.value()->note.empty());
}

/// An ordinary DVD, a drive with the usual firmware, a CD and an unknown drive have no game disc. An unknown drive and
/// a CD get no vendor command.
TEST(GameDisc, OtherDiscsAndDrives) {
    KreonDriveState dvd;
    dvd.whole = dvd.video;
    KreonDriveState plain;
    plain.kreon = false;
    KreonDriveState cd;
    cd.profile = profile::cd_rom;
    KreonDriveState other;
    other.name = "PLEXTOR DVDR   PX-716A";
    for (auto* state : {&dvd, &plain, &cd, &other}) {
        Drive drive(std::make_unique<KreonDrive>(*state));
        auto disc = open_game_disc(drive);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        EXPECT_FALSE(disc.value().has_value()) << state->name;
        EXPECT_EQ(state->lock, 0);
    }
    EXPECT_EQ(cd.vendor_commands, 0);
    EXPECT_EQ(other.vendor_commands, 0);
}

/// The state of an emulated LG GDR drive.
struct GdrDriveState : EmulatedGameDrive::State {
    /// Sets the name of the drive.
    GdrDriveState() { name = "HL-DT-STDVD-ROM GDR8163B"; }

    u32 magic_at{0x18};        ///< The place of the mark of the disc.
    u32 magic{0x5D1C9EA3};     ///< The mark.
    s32 sectors{2294912};      ///< The size of the disc.
    s32 layer{2294912};        ///< The size of the first layer.
    s32 ready_blocks{5};       ///< The blocks that come in the cache for one read.
    int failures{0};           ///< The number of reads that give a damaged first block.
    int reads{0};              ///< The number of reads into the cache.
    bool has_structure{true};  ///< The drive gives the physical format information.
};

/// Gives the data of a sector of the emulated Nintendo disc: sector 0 has the mark.
std::vector<u8> nintendo_sector(const GdrDriveState& state, s32 lba) {
    auto out = sector_data(lba);
    if (lba == 0) {
        put_be32(out.data() + state.magic_at, state.magic);
    }
    return out;
}

/// An LG drive that reports an error for each read of the disc, but keeps the raw frames in its cache.
class GdrDrive final : public EmulatedGameDrive {
public:
    /// Makes a drive with a state.
    explicit GdrDrive(GdrDriveState& state) : EmulatedGameDrive(state), state_(state) {}

protected:
    /// Answers READ (12) with streaming, the cache command, the disc structure and READ (10).
    ScsiStatus answer(const Cdb& cdb, std::span<u8> data) override {
        const auto& b = cdb.bytes;
        if (b[0] == 0xA8 && b[10] == 0x80 && be32(b, 6) == 16) {
            const auto lba = static_cast<s32>(be32(b, 2));
            // A read that continues does not start again at the beginning of the cache.
            if (lba != cached_ + 16 * state_.ready_blocks) {
                cached_ = lba;
            }
            ++state_.reads;
            return refused(3, 0x11);
        }
        if (b[0] == 0xE7 && b[1] == 'H' && b[2] == 'I' && b[3] == 'T' && b[4] == 1) {
            const u32 at = be32(b, 6) - 0x80000000U;
            EXPECT_EQ(be16(b, 10), 16 * 2064);
            const s32 index = static_cast<s32>(at / (16 * 2064));
            if (index >= state_.ready_blocks) {
                return {};
            }
            const s32 lba = cached_ + index * 16;
            std::vector<u8> sectors;
            for (s32 i = 0; i < 16; ++i) {
                const auto sector = nintendo_sector(state_, lba + i);
                sectors.insert(sectors.end(), sector.begin(), sector.end());
            }
            const bool layer1 = lba >= state_.layer;
            const s32 number = lba + 0x30000 - (layer1 ? 2 * (state_.layer + 0x30000) : 0);
            auto frames = nintendo_block(sectors, number, layer1, 0x100U + static_cast<u32>(lba / 16 % 16));
            if (lba > 0 && state_.failures > 0) {
                --state_.failures;
                frames[3000] ^= 1U;
            }
            std::copy(frames.begin(), frames.end(), data.begin());
            return {};
        }
        if (b[0] == 0xAD && state_.has_structure) {
            const u32 end = static_cast<u32>(state_.layer) + 0x30000 - 1;
            data[17] = static_cast<u8>(end >> 16U);
            data[18] = static_cast<u8>(end >> 8U);
            data[19] = static_cast<u8>(end);
            return {};
        }
        if (b[0] == 0x28) {
            return static_cast<s32>(be32(b, 2)) >= state_.sectors ? refused(5, 0x21) : refused(3, 0x11);
        }
        return refused(5, 0x20);
    }

private:
    GdrDriveState& state_;
    s32 cached_{-1000};
};

/// Reads sectors and compares them with the disc.
void expect_sectors(DiscReader& reader, const GdrDriveState& state, s32 lba, s32 count) {
    std::vector<u8> out(static_cast<usize>(count) * 2048);
    auto ok = reader.read_data(lba, static_cast<u32>(count), out);
    ASSERT_TRUE(ok.ok()) << ok.error().message;
    for (s32 i = 0; i < count; ++i) {
        const auto expected = nintendo_sector(state, lba + i);
        EXPECT_TRUE(std::equal(expected.begin(), expected.end(), out.begin() + i * 2048)) << lba + i;
    }
}

/// Finds a GameCube disc and a Wii disc with one layer, and reads the start, a part that is not aligned, and the end.
TEST(GameDisc, GdrReadsGameCubeAndWii) {
    GdrDriveState cube;
    cube.magic_at = 0x1C;
    cube.magic = 0xC2339F3D;
    cube.sectors = cube.layer = 712880;
    GdrDriveState wii;
    for (auto* state : {&cube, &wii}) {
        Drive drive(std::make_unique<GdrDrive>(*state));
        auto disc = open_game_disc(drive);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        ASSERT_TRUE(disc.value().has_value());
        auto& game = *disc.value();
        EXPECT_EQ(game.kind, state == &cube ? GameDiscKind::gamecube : GameDiscKind::wii);
        EXPECT_EQ(game.sectors, state->sectors);
        expect_sectors(*game.reader, *state, 0, 32);
        expect_sectors(*game.reader, *state, 1003, 170);
        expect_sectors(*game.reader, *state, game.sectors - 20, 20);
        std::vector<u8> out(4096);
        EXPECT_FALSE(game.reader->read_data(game.sectors - 1, 2, out).ok());
        EXPECT_FALSE(game.reader->read_data(-1, 1, out).ok());
    }
}

/// Reads the two layers of a Wii disc. Without the size of the first layer, the function fails.
TEST(GameDisc, GdrReadsTwoLayers) {
    GdrDriveState state;
    state.sectors = 4155840;
    state.layer = 2084960;
    {
        Drive drive(std::make_unique<GdrDrive>(state));
        auto disc = open_game_disc(drive);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        ASSERT_TRUE(disc.value().has_value());
        EXPECT_EQ(disc.value()->sectors, 4155840);
        expect_sectors(*disc.value()->reader, state, state.layer - 40, 80);
        expect_sectors(*disc.value()->reader, state, state.sectors - 16, 16);
    }
    state.has_structure = false;
    Drive drive(std::make_unique<GdrDrive>(state));
    auto disc = open_game_disc(drive);
    ASSERT_FALSE(disc.ok());
    EXPECT_EQ(disc.error().code, ErrorCode::unsupported);
}

/// Loads a damaged block again, and fails when all attempts give a damaged block. A cache with one block also works.
TEST(GameDisc, GdrRetriesAndFails) {
    GdrDriveState state;
    Drive drive(std::make_unique<GdrDrive>(state));
    auto disc = open_game_disc(drive);
    ASSERT_TRUE(disc.ok() && disc.value().has_value());
    auto& reader = *disc.value()->reader;
    state.failures = 2;
    expect_sectors(reader, state, 1600, 16);
    EXPECT_EQ(state.failures, 0);
    state.failures = 5;
    std::vector<u8> out(2048);
    auto failed = reader.read_data(3200, 1, out);
    ASSERT_FALSE(failed.ok());
    EXPECT_EQ(failed.error().code, ErrorCode::io);
    // The reads of one group of 80 sectors use the cache.
    const int before = state.reads;
    expect_sectors(reader, state, 4800, 80);
    EXPECT_EQ(state.reads, before + 2);
    state.ready_blocks = 1;
    expect_sectors(reader, state, 8000, 48);
}

/// An ordinary DVD in an LG drive has no mark, and the reader is not used.
TEST(GameDisc, GdrWithOtherDisc) {
    GdrDriveState state;
    state.magic = 0;
    Drive drive(std::make_unique<GdrDrive>(state));
    auto disc = open_game_disc(drive);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    EXPECT_FALSE(disc.value().has_value());
    EXPECT_STREQ(game_disc_name(GameDiscKind::wii), "Wii");
    EXPECT_STREQ(game_disc_name(GameDiscKind::xbox), "Xbox");
    EXPECT_STREQ(game_disc_name(GameDiscKind::xbox_360), "Xbox 360");
    EXPECT_STREQ(game_disc_name(GameDiscKind::gamecube), "GameCube");
}

}  // namespace
}  // namespace dc::cd

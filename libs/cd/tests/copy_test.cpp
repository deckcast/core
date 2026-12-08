// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"
#include "emulated_disc.hpp"

#include <deckcast/cd/copy.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dc::cd {
namespace {

/// A disc with a known layout that gives the Q sub-channel of each sector.
struct QDisc {
    DiscLayout truth;            ///< The real layout of the disc.
    std::set<std::int32_t> bad;  ///< Sectors whose Q has a bad CRC.
    int reads{0};                ///< The number of Q reads.

    /// Gives the TOC of the disc.
    [[nodiscard]] Toc toc() const {
        Toc toc;
        const auto starts = layout_track_starts(truth);
        for (std::size_t t = 0; t < starts.size(); ++t) {
            TocTrack track;
            track.number = static_cast<int>(t) + 1;
            track.lba = starts[t];
            track.pre_emphasis = truth.tracks[t].pre_emphasis;
            track.copy_permitted = truth.tracks[t].copy_permitted;
            toc.tracks.push_back(track);
        }
        toc.leadout = layout_sectors(truth);
        return toc;
    }

    /// Gives the Q sub-channel of a sector: an ISRC at sectors 7 mod 50, the catalogue number at
    /// sectors 3 mod 97, and otherwise the position.
    [[nodiscard]] QSubchannel at(std::int32_t lba) const {
        const auto starts = layout_track_starts(truth);
        std::size_t t = 0;
        while (t + 1 < starts.size() && lba >= starts[t + 1] - truth.tracks[t + 1].pregap) {
            ++t;
        }
        QSubchannel q;
        q.crc_ok = bad.count(lba) == 0;
        if (lba % 50 == 7 && !truth.tracks[t].isrc.empty()) {
            q.kind = QKind::isrc;
            q.isrc = truth.tracks[t].isrc;
            return q;
        }
        if (lba % 97 == 3 && !truth.mcn.empty()) {
            q.kind = QKind::catalog;
            q.catalog = truth.mcn;
            return q;
        }
        q.kind = QKind::position;
        q.track = static_cast<int>(t) + 1;
        q.absolute = lba;
        if (lba < starts[t]) {
            q.index = 0;
            q.relative = starts[t] - lba;
        } else {
            const auto& indexes = truth.tracks[t].indexes;
            q.index = 1 + static_cast<int>(std::count_if(indexes.begin(), indexes.end(),
                                                         [&](std::int32_t i) { return i <= lba - starts[t]; }));
            q.relative = lba - starts[t];
        }
        return q;
    }

    /// Gives a QSource that reads this disc.
    QSource source() {
        return [this](std::int32_t lba) -> Result<QSubchannel> {
            ++reads;
            return at(lba);
        };
    }
};

/// Makes a disc with four tracks: pregaps of 150, 0 and 37 sectors, ISRCs, pre-emphasis and an MCN.
QDisc four_tracks() {
    QDisc disc;
    BurnTrack one;
    one.sectors = 1000;
    one.isrc = "GBAAA2600001";
    BurnTrack two;
    two.pregap = 150;
    two.sectors = 900;
    two.isrc = "GBAAA2600002";
    two.pre_emphasis = true;
    BurnTrack three;
    three.sectors = 800;
    BurnTrack four;
    four.pregap = 37;
    four.sectors = 500;
    four.copy_permitted = true;
    disc.truth.tracks = {one, two, three, four};
    disc.truth.mcn = "0123456789012";
    return disc;
}

/// Checks that two layouts have the same tracks and catalogue number.
void expect_same(const DiscLayout& actual, const DiscLayout& expected) {
    EXPECT_EQ(actual.mcn, expected.mcn);
    ASSERT_EQ(actual.tracks.size(), expected.tracks.size());
    for (std::size_t t = 0; t < expected.tracks.size(); ++t) {
        SCOPED_TRACE("track " + std::to_string(t + 1));
        EXPECT_EQ(actual.tracks[t].sectors, expected.tracks[t].sectors);
        EXPECT_EQ(actual.tracks[t].pregap, expected.tracks[t].pregap);
        EXPECT_EQ(actual.tracks[t].indexes, expected.tracks[t].indexes);
        EXPECT_EQ(actual.tracks[t].isrc, expected.tracks[t].isrc);
        EXPECT_EQ(actual.tracks[t].pre_emphasis, expected.tracks[t].pre_emphasis);
        EXPECT_EQ(actual.tracks[t].copy_permitted, expected.tracks[t].copy_permitted);
    }
}

/// The scan finds the pregaps, the ISRCs, the catalogue number and the flags.
TEST(ScanLayout, FindsPregapsAndCodes) {
    auto disc = four_tracks();
    disc.bad = {20, 500, 1300, 2000};
    auto layout = scan_layout(disc.toc(), disc.source());
    ASSERT_TRUE(layout) << layout.error().message;
    expect_same(layout.value(), disc.truth);
    EXPECT_LT(disc.reads, 2000);
}

/// With find_indexes, the scan also finds index 2 and higher.
TEST(ScanLayout, FindsIndexes) {
    auto disc = four_tracks();
    disc.truth.tracks[0].indexes = {236};
    disc.truth.tracks[1].indexes = {100, 101, 420};
    ScanOptions options;
    options.find_indexes = true;
    auto layout = scan_layout(disc.toc(), disc.source(), options);
    ASSERT_TRUE(layout) << layout.error().message;
    expect_same(layout.value(), disc.truth);
}

/// Without find_isrc, the scan reads no codes.
TEST(ScanLayout, CanSkipTheCodes) {
    auto disc = four_tracks();
    ScanOptions options;
    options.find_isrc = false;
    auto layout = scan_layout(disc.toc(), disc.source(), options);
    ASSERT_TRUE(layout) << layout.error().message;
    EXPECT_TRUE(layout.value().mcn.empty());
    EXPECT_TRUE(layout.value().tracks[0].isrc.empty());
    EXPECT_EQ(layout.value().tracks[1].pregap, 150);
}

/// A disc whose audio does not start at LBA 0, or that has no audio, is refused.
TEST(ScanLayout, RefusesHiddenTracksAndDataDiscs) {
    auto disc = four_tracks();
    Toc toc = disc.toc();
    toc.tracks[0].lba = 150;
    auto hidden = scan_layout(toc, disc.source());
    ASSERT_FALSE(hidden);
    EXPECT_EQ(hidden.error().code, ErrorCode::unsupported);
    Toc data;
    TocTrack track;
    track.number = 1;
    track.audio = false;
    data.tracks.push_back(track);
    data.leadout = 1000;
    auto none = scan_layout(data, disc.source());
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code, ErrorCode::unsupported);
}

/// The progress callback can cancel the scan.
TEST(ScanLayout, CanBeCancelled) {
    auto disc = four_tracks();
    auto layout = scan_layout(disc.toc(), disc.source(), {}, [](double) { return false; });
    ASSERT_FALSE(layout);
    EXPECT_EQ(layout.error().code, ErrorCode::conflict);
}

/// A rip of the disc gives the whole audio stream from LBA 0, with the read offset corrected.
TEST(RipDisc, GivesTheWholeStream) {
    test::EmulatedDisc disc({0, 1150}, 1950);
    test::EmulatedReader reader(disc, true);
    RipOptions options;
    options.read_offset = 6;
    std::vector<std::uint8_t> stream;
    double last = -1.0;
    auto rip = rip_disc(
        reader, disc.toc, options,
        [&](std::span<const std::uint8_t> data) -> Result<void> {
            stream.insert(stream.end(), data.begin(), data.end());
            return {};
        },
        [&](double p) {
            EXPECT_GE(p, last);
            last = p;
            return true;
        });
    ASSERT_TRUE(rip) << rip.error().message;
    EXPECT_TRUE(rip.value().ok());
    EXPECT_EQ(rip.value().tracks.size(), 2U);
    ASSERT_EQ(stream.size(), std::size_t{1950} * sector_bytes);
    EXPECT_EQ(stream, disc.bytes(6 * 4, static_cast<std::int64_t>(stream.size())));
    EXPECT_LE(last, 1.0);
}

/// Gives a byte of the 12-byte Q sub-channel in BCD.
std::uint8_t bcd(int value) {
    return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

/// A drive that answers READ TOC and READ CD (with the formatted Q sub-channel) from a disc with a
/// layout, and that writes like a simple writer: it keeps each written sector.
class CopyTransport final : public ScsiTransport {
public:
    /// Makes a source drive for a disc (with a disc model), or a blank target drive (without).
    explicit CopyTransport(QDisc* disc) : disc_(disc) {}

    /// Answers one command.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<std::uint8_t> data, DataDirection,
                               std::chrono::milliseconds) override {
        const std::uint8_t op = cdb.bytes[0];
        const auto lba32 = [&] {
            return static_cast<std::int32_t>((std::uint32_t{cdb.bytes[2]} << 24U) |
                                             (std::uint32_t{cdb.bytes[3]} << 16U) |
                                             (std::uint32_t{cdb.bytes[4]} << 8U) | cdb.bytes[5]);
        };
        switch (op) {
            case 0x00:
            case 0xBB:
            case 0x55:
            case 0x5D:
            case 0x35: return ScsiStatus{};
            case 0x43: {
                if (disc_ == nullptr || (cdb.bytes[2] & 0x0F) != 0) {
                    return check(5, 0x24);
                }
                const Toc toc = disc_->toc();
                std::vector<std::int32_t> lbas;
                for (const auto& t : toc.tracks) {
                    lbas.push_back(t.lba);
                }
                const auto response = test::toc_response(lbas, toc.leadout);
                std::memcpy(data.data(), response.data(), std::min(data.size(), response.size()));
                return ScsiStatus{};
            }
            case 0xBE: return read_cd(lba32(), cdb, data);
            case 0x51: {
                std::vector<std::uint8_t> info(34, 0);
                info[1] = 32;
                info[17] = 97;  // Lead-in 97:26:66.
                info[18] = 26;
                info[19] = 66;
                info[21] = 79;  // Capacity 79:59:74.
                info[22] = 59;
                info[23] = 74;
                std::memcpy(data.data(), info.data(), std::min(data.size(), info.size()));
                return ScsiStatus{};
            }
            case 0x5A: {
                std::vector<std::uint8_t> sense(8 + 0x34, 0);
                sense[8] = 0x05;
                sense[9] = 0x32;
                std::memcpy(data.data(), sense.data(), std::min(data.size(), sense.size()));
                return ScsiStatus{};
            }
            case 0x2A: {
                const std::int32_t lba = lba32();
                const int count = (cdb.bytes[7] << 8) | cdb.bytes[8];
                const std::size_t size = data.size() / static_cast<std::size_t>(count);
                for (int i = 0; i < count; ++i) {
                    written[lba + i].assign(
                        data.begin() + static_cast<std::ptrdiff_t>(i) * static_cast<std::ptrdiff_t>(size),
                        data.begin() + static_cast<std::ptrdiff_t>(i + 1) * static_cast<std::ptrdiff_t>(size));
                }
                return ScsiStatus{};
            }
            default: return check(5, 0x20);
        }
    }

    std::map<std::int32_t, std::vector<std::uint8_t>> written;  ///< The written sectors by LBA.

private:
    /// Gives a status with CHECK CONDITION and sense data.
    static ScsiStatus check(int key, int asc) {
        ScsiStatus status;
        status.status = 2;
        status.sense.key = key;
        status.sense.asc = asc;
        return status;
    }

    /// Answers READ CD: audio bytes from the position, and the formatted Q sub-channel when asked.
    Result<ScsiStatus> read_cd(std::int32_t lba, const Cdb& cdb, std::span<std::uint8_t> data) {
        const std::uint32_t count =
            (std::uint32_t{cdb.bytes[6]} << 16U) | (std::uint32_t{cdb.bytes[7]} << 8U) | cdb.bytes[8];
        const bool q = (cdb.bytes[10] & 0x07U) == 0x02;
        const bool c2 = (cdb.bytes[9] & 0x06U) != 0;
        const std::size_t size = std::size_t{2352} + (c2 ? std::size_t{294} : 0U) + (q ? std::size_t{16} : 0U);
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::int32_t s = lba + static_cast<std::int32_t>(i);
            auto sector = data.subspan(i * size, size);
            std::fill(sector.begin(), sector.end(), std::uint8_t{0});
            for (std::size_t b = 0; b < 2352; ++b) {
                sector[b] = static_cast<std::uint8_t>((static_cast<std::size_t>(s) * 2352 + b) * 13 >> 3);
            }
            if (q) {
                sector_q(s, sector.subspan(2352 + (c2 ? 294 : 0), 12));
            }
        }
        return ScsiStatus{};
    }

    /// Writes the formatted Q of a sector: a position only, in BCD, with its CRC.
    void sector_q(std::int32_t lba, std::span<std::uint8_t> out) const {
        const QSubchannel q = disc_->at(lba);
        std::vector<std::uint8_t> bytes;
        if (q.kind == QKind::position) {
            const std::int32_t rel = q.relative;
            const std::int32_t abs = lba + 150;
            bytes = {0x01, bcd(q.track),    bcd(q.index),         bcd(rel / 4500), bcd((rel / 75) % 60), bcd(rel % 75),
                     0,    bcd(abs / 4500), bcd((abs / 75) % 60), bcd(abs % 75)};
        } else {
            bytes.assign(10, 0);  // Another ADR: not used by the scan here.
        }
        test::put_crc(bytes);
        std::copy(bytes.begin(), bytes.end(), out.begin());
    }

    QDisc* disc_;
};

/// A copy reads the layout and the stream of the source and writes the same stream to the target.
TEST(CopyDisc, CopiesLayoutAndAudio) {
    auto disc = four_tracks();
    disc.truth.mcn.clear();
    for (auto& t : disc.truth.tracks) {
        t.isrc.clear();  // The emulated drive gives positions only, and a TOC without flags.
        t.pre_emphasis = false;
        t.copy_permitted = false;
    }
    auto source_transport = std::make_unique<CopyTransport>(&disc);
    auto target_transport = std::make_unique<CopyTransport>(nullptr);
    CopyTransport& target_state = *target_transport;
    Drive source(std::move(source_transport));
    Drive target(std::move(target_transport));
    const auto image = std::filesystem::temp_directory_path() / "dc_copy_test.bin";
    CopyOptions options;
    options.rip.use_c2 = false;
    options.burn.poll_interval = std::chrono::milliseconds(0);
    auto report = copy_disc(source, target, image, options);
    ASSERT_TRUE(report) << report.error().message;
    expect_same(report.value().layout, disc.truth);
    EXPECT_TRUE(report.value().rip.ok());
    const std::int32_t total = layout_sectors(disc.truth);
    EXPECT_EQ(std::filesystem::file_size(image), static_cast<std::uintmax_t>(total) * sector_bytes);
    for (const std::int32_t lba : {0, 1000, total - 1}) {
        ASSERT_EQ(target_state.written.count(lba), 1U) << lba;
        const auto& sector = target_state.written[lba];
        EXPECT_EQ(sector[17], static_cast<std::uint8_t>((static_cast<std::size_t>(lba) * 2352 + 17) * 13 >> 3));
    }
    std::filesystem::remove(image);
}

}  // namespace
}  // namespace dc::cd

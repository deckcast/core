// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated CD, DVD and BD writer for the burn tests: it keeps the commands and the sectors that a
/// program sends, and it records the first error in the order of the commands.

#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::cd::test {

/// Gives a status with CHECK CONDITION and sense data.
inline ScsiStatus check(int key, int asc, int ascq = 0) {
    ScsiStatus status;
    status.status = 2;
    status.sense.key = key;
    status.sense.asc = asc;
    status.sense.ascq = ascq;
    return status;
}

/// Reads a big-endian 32-bit LBA from a CDB.
inline s32 cdb_lba(const Cdb& cdb) {
    return static_cast<s32>((u32{cdb.bytes[2]} << 24U) | (u32{cdb.bytes[3]} << 16U) | (u32{cdb.bytes[4]} << 8U) |
                            cdb.bytes[5]);
}

/// An emulated CD writer: it keeps what the program sends and checks the order of the writes.
struct BurnerState {
    bool blank{true};           ///< The disc is blank.
    bool erasable{false};       ///< The disc is a CD-RW.
    s32 lead_in_start{-11634};  ///< The lead-in start (ATIP 97:26:66).
    s32 last_lead_out{359849};  ///< The capacity (79:59:74).
    int busy_writes{0};         ///< Each n-th write reports "long write in progress" once.
    int busy_polls{0};          ///< TEST UNIT READY reports "in progress" this many times after a sync or blank.
    std::vector<u8> mode_page;  ///< The page of the last MODE SELECT.
    std::vector<u8> cue_sheet;  ///< The last cue sheet.
    u16 write_speed{0};         ///< The last write speed.
    std::map<s32, std::vector<u8>> sectors;   ///< The written sectors by LBA.
    s32 next_lba{0};                          ///< The LBA that the next write must have.
    bool writing{false};                      ///< A write has started.
    bool synced{false};                       ///< SYNCHRONIZE CACHE was received.
    int blanked{-1};                          ///< The last blanking type, or -1.
    int write_count{0};                       ///< The number of WRITE commands that were accepted or refused.
    int pending_busy{0};                      ///< TEST UNIT READY answers left with "in progress".
    std::string error;                        ///< The first protocol error that the emulator found.
    std::vector<std::vector<u8>> mode_pages;  ///< The pages of all MODE SELECT commands.
    std::vector<s32> track_nwas;              ///< The next writable addresses given for track at once.
    s32 written_end{0};                       ///< The LBA after the last written sector.
    int link_sectors{0};                      ///< Track at once: the link sectors between two tracks, after the pregap.
    bool nwa_invalid{false};                  ///< READ TRACK INFORMATION gives NWA_V = 0.
    int close_function{-1};                   ///< The close function of the last CLOSE TRACK/SESSION, or -1.
    u16 profile{0x0009};                      ///< The current profile of GET CONFIGURATION (CD-R).
    bool appendable{false};                   ///< READ DISC INFORMATION gives an incomplete (appendable) disc.
    int last_track{1};                        ///< The last track in the last session of READ DISC INFORMATION.
    int background_format{3};                 ///< The BG format status of READ DISC INFORMATION.
    s32 data_start{0};                        ///< DVD and BD: the next writable address of the empty disc.
    u32 reserved{0};                          ///< The size of the last RESERVE TRACK, or 0.
    std::vector<u8> format_list;              ///< The parameter list of the last FORMAT UNIT.
    std::vector<std::pair<int, int>> closes;  ///< Each CLOSE TRACK/SESSION: the close function and the track.
    std::vector<u32> info_tracks;             ///< The track number of each READ TRACK INFORMATION.
    std::set<s32> bad_reads;                  ///< Sectors that READ (10) cannot read.
    std::vector<s32> track_starts;            ///< The first LBA of each written run of sectors: one for each track.
    u32 l0_capacity{2086912};                 ///< DL DVD: the L0 capacity of READ DISC STRUCTURE format 20h.
    std::vector<u32> layer_breaks;            ///< The L0 capacity of each SEND DISC STRUCTURE format 20h.
    bool rezeroed{false};                     ///< REZERO UNIT was received.
    bool tray_locked{false};                  ///< The last PREVENT ALLOW MEDIUM REMOVAL locked the tray.
    std::vector<u16> profiles{0x0009, 0x000A, 0x0011, 0x001B, 0x002B, 0x0041, 0x0043};  ///< The profile list.
    bool regions{true};           ///< The drive has DVD regions (RPC Phase II).
    u8 region_mask{0xFE};         ///< The region mask of REPORT KEY: region 1.
    int region_changes{4};        ///< The region changes that the user has left.
    std::vector<u8> region_sent;  ///< The parameter list of the last SEND KEY.
    bool bd_formatted{false};     ///< READ FORMAT CAPACITIES of a BD-RE gives a formatted disc.
    int sao_sessions{0};          ///< CD sessions that a session-at-once write closed with multi-session 11b.
    s32 session_gap_extra{0};     ///< Sectors that the drive adds to the gap before the next session.
    std::vector<std::vector<u8>> cue_sheets;  ///< All cue sheets, in order.

    /// Tells if the profile is a CD profile.
    [[nodiscard]] bool cd() const noexcept { return profile >= 0x0008 && profile <= 0x000A; }
};

/// The SCSI transport of the emulated writer.
class EmulatedBurner final : public ScsiTransport {
public:
    /// Makes a writer with a shared state.
    explicit EmulatedBurner(std::shared_ptr<BurnerState> state) : state_(std::move(state)) {}

    /// Answers one command.
    Result<ScsiStatus> execute(const Cdb& cdb, std::span<u8> data, DataDirection direction,
                               std::chrono::milliseconds) override {
        BurnerState& s = *state_;
        switch (cdb.bytes[0]) {
            case 0x00:
                if (s.pending_busy > 0) {
                    --s.pending_busy;
                    return check(2, 0x04, 0x08);
                }
                return ScsiStatus{};
            case 0x51: {
                std::vector<u8> info(34, 0);
                info[1] = 32;
                info[2] = static_cast<u8>((s.blank ? 0 : (s.appendable ? 1 : 2)) | (s.erasable ? 0x10 : 0));
                info[6] = static_cast<u8>(s.last_track);
                info[7] = static_cast<u8>(s.background_format);
                const auto put_msf = [&](usize at, s32 lba) {
                    const s32 raw = lba < -150 ? lba + 450150 : lba + 150;
                    info[at] = static_cast<u8>(raw / 4500);
                    info[at + 1] = static_cast<u8>((raw / 75) % 60);
                    info[at + 2] = static_cast<u8>(raw % 75);
                };
                put_msf(17, s.lead_in_start);
                put_msf(21, s.last_lead_out);
                std::copy_n(info.begin(), std::min(info.size(), data.size()), data.begin());
                return ScsiStatus{};
            }
            case 0xBB: s.write_speed = static_cast<u16>((cdb.bytes[4] << 8) | cdb.bytes[5]); return ScsiStatus{};
            case 0x5A: {
                if ((cdb.bytes[2] & 0x3F) == 0x2A) {
                    return capabilities(data);
                }
                // Header (8 bytes, no block descriptors) and a Write Parameters page from the drive.
                std::vector<u8> sense(8 + 0x34, 0);
                sense[8] = 0x85;  // PS and page 05h.
                sense[9] = 0x32;
                sense[10] = 0x21;  // LS_V and TAO, as an old value.
                sense[11] = 0xC4;
                sense[12] = 0x08;
                sense[16] = 0x20;
                sense[22] = 0x00;
                sense[23] = 0x96;  // Audio pause length 150.
                std::copy_n(sense.begin(), std::min(sense.size(), data.size()), data.begin());
                return ScsiStatus{};
            }
            case 0x55:
                expect(direction == DataDirection::to_device, "MODE SELECT without data");
                s.mode_page.assign(data.begin() + 8, data.end());
                s.mode_pages.push_back(s.mode_page);
                return ScsiStatus{};
            case 0x52: return track_information(cdb, data);
            case 0x43: return read_toc(cdb, data);
            case 0x01: s.rezeroed = true; return ScsiStatus{};
            case 0x1E: s.tray_locked = (cdb.bytes[4] & 0x01) != 0; return ScsiStatus{};
            case 0xA4: return report_key(cdb, data);
            case 0xA3:
                expect(direction == DataDirection::to_device && data.size() == 8 && (cdb.bytes[10] & 0x3F) == 0x06,
                       "SEND KEY without a region");
                if (!s.regions || s.region_changes == 0) {
                    return check(5, 0x6F, 0x04);
                }
                s.region_sent.assign(data.begin(), data.end());
                s.region_mask = data[4];
                --s.region_changes;
                return ScsiStatus{};
            case 0x23: return format_capacities(data);
            case 0x46: {
                if ((cdb.bytes[1] & 0x03) == 0) {
                    return profile_list(data);
                }
                std::vector<u8> header(8, 0);
                header[3] = 4;
                header[6] = static_cast<u8>(s.profile >> 8U);
                header[7] = static_cast<u8>(s.profile & 0xFFU);
                std::copy_n(header.begin(), std::min(header.size(), data.size()), data.begin());
                return ScsiStatus{};
            }
            case 0x53:
                s.reserved =
                    (u32{cdb.bytes[5]} << 24U) | (u32{cdb.bytes[6]} << 16U) | (u32{cdb.bytes[7]} << 8U) | cdb.bytes[8];
                return ScsiStatus{};
            case 0x04:
                expect(direction == DataDirection::to_device && data.size() == 12, "FORMAT UNIT without a list");
                s.format_list.assign(data.begin(), data.end());
                s.background_format = 2;
                return ScsiStatus{};
            case 0x5B:
                s.close_function = cdb.bytes[2];
                s.closes.emplace_back(cdb.bytes[2], (cdb.bytes[4] << 8) | cdb.bytes[5]);
                expect((cdb.bytes[1] & 0x01) != 0, "CLOSE TRACK/SESSION without IMMED");
                if (s.close_function == 2) {
                    s.blank = false;
                }
                s.pending_busy = s.busy_polls;
                return ScsiStatus{};
            case 0xAD: return read_disc_structure(cdb, data);
            case 0xBF: {
                expect(direction == DataDirection::to_device && data.size() == 12 && cdb.bytes[7] == 0x20,
                       "SEND DISC STRUCTURE without a layer boundary");
                expect(s.sectors.empty(), "SEND DISC STRUCTURE after a WRITE");
                if (!s.blank || (s.profile != 0x0015 && s.profile != 0x0016 && s.profile != 0x002B)) {
                    return check(5, 0x30, 0x05);  // The medium does not take this structure.
                }
                const u32 l0 = (u32{data[8]} << 24U) | (u32{data[9]} << 16U) | (u32{data[10]} << 8U) | data[11];
                s.layer_breaks.push_back(l0);
                s.l0_capacity = l0;
                return ScsiStatus{};
            }
            case 0x5D:
                s.cue_sheet.assign(data.begin(), data.end());
                s.cue_sheets.push_back(s.cue_sheet);
                return ScsiStatus{};
            case 0x2A: return write(cdb, data);
            case 0x28: return read(cdb, data);
            case 0x35:
                s.synced = true;
                s.pending_busy = s.busy_polls;
                if (s.writing) {
                    s.blank = false;
                    // A CD session at once with multi-session 11b leaves the disc appendable.
                    const bool sao = s.mode_page.size() > 3 && (s.mode_page[2] & 0x0F) == 0x02;
                    if (s.cd() && sao) {
                        s.appendable = (s.mode_page[3] & 0xC0) == 0xC0;
                        if (s.appendable) {
                            ++s.sao_sessions;
                        }
                    }
                }
                return ScsiStatus{};
            case 0xA1:
                s.blanked = cdb.bytes[1] & 0x07;
                expect((cdb.bytes[1] & 0x10) != 0, "BLANK without IMMED");
                s.blank = true;
                s.pending_busy = s.busy_polls;
                return ScsiStatus{};
            default: return check(5, 0x20);
        }
    }

private:
    /// Notes the first protocol error.
    void expect(bool condition, const std::string& error) {
        if (!condition && state_->error.empty()) {
            state_->error = error;
        }
    }

    /// Answers READ TRACK INFORMATION. On a CD it must ask for the invisible track: the next writable
    /// address is after the last track, its pregap of 150 sectors and the link sectors. On a DVD or BD
    /// the next writable address is data_start, or the end of the data.
    Result<ScsiStatus> track_information(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        const u32 asked =
            (u32{cdb.bytes[2]} << 24U) | (u32{cdb.bytes[3]} << 16U) | (u32{cdb.bytes[4]} << 8U) | cdb.bytes[5];
        s.info_tracks.push_back(asked);
        expect(cdb.bytes[1] == 0x01 && (!s.cd() || asked == 0xFF),
               "READ TRACK INFORMATION not for the invisible track");
        // After a session: the lead-out (6750 sectors after the first session, 2250 after the others), the
        // lead-in of the next session (4500) and its pregap (150).
        const s32 nwa = !s.cd() ? std::max(s.data_start, s.written_end)
                        : s.sao_sessions > 0
                            ? s.written_end + (s.sao_sessions == 1 ? 11400 : 6900) + s.session_gap_extra
                        : s.track_nwas.empty() ? 0
                                               : s.written_end + 150 + s.link_sectors;
        s.track_nwas.push_back(nwa);
        s.writing = true;
        // Session at once writes the pregap of the first track before the next writable address.
        const bool sao = s.mode_page.size() > 2 && (s.mode_page[2] & 0x0F) == 0x02;
        s.next_lba = s.cd() && sao ? nwa - 150 : nwa;
        std::vector<u8> info(36, 0);
        info[1] = 34;
        info[2] = static_cast<u8>(s.track_nwas.size());
        info[6] = 0x40;  // Blank.
        info[7] = s.nwa_invalid ? 0x00 : 0x01;
        const auto put = [&](usize at, s32 value) {
            for (usize i = 0; i < 4; ++i) {
                info[at + i] = static_cast<u8>(static_cast<u32>(value) >> (24U - 8U * i));
            }
        };
        put(8, nwa);
        put(12, nwa);
        put(16, s.last_lead_out - nwa);
        put(24, s.cd() ? 0 : s.last_lead_out);
        std::copy_n(info.begin(), std::min(info.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers READ TOC format 1 (session information): the last written track is the first track of the last
    /// session. Other formats, and a disc with no written track, are refused.
    Result<ScsiStatus> read_toc(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        if ((cdb.bytes[2] & 0x0F) != 1 || s.track_starts.empty()) {
            return check(5, 0x24);
        }
        std::vector<u8> toc(12, 0);
        toc[1] = 10;
        toc[2] = 1;
        toc[3] = static_cast<u8>(s.track_starts.size());
        toc[5] = 0x14;  // ADR 1, data track.
        toc[6] = static_cast<u8>(s.track_starts.size());
        const auto start = static_cast<u32>(s.track_starts.back());
        for (usize i = 0; i < 4; ++i) {
            toc[8 + i] = static_cast<u8>(start >> (24U - 8U * i));
        }
        std::copy_n(toc.begin(), std::min(toc.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers GET CONFIGURATION with RT 00b: the header and the profile list (feature 0000h).
    Result<ScsiStatus> profile_list(std::span<u8> data) {
        BurnerState& s = *state_;
        std::vector<u8> out(8 + 4 + 4 * s.profiles.size(), 0);
        const auto length = static_cast<u32>(out.size() - 4);
        out[2] = static_cast<u8>(length >> 8U);
        out[3] = static_cast<u8>(length & 0xFFU);
        out[6] = static_cast<u8>(s.profile >> 8U);
        out[7] = static_cast<u8>(s.profile & 0xFFU);
        out[10] = 0x03;  // Persistent and current.
        out[11] = static_cast<u8>(4 * s.profiles.size());
        for (usize i = 0; i < s.profiles.size(); ++i) {
            out[12 + 4 * i] = static_cast<u8>(s.profiles[i] >> 8U);
            out[13 + 4 * i] = static_cast<u8>(s.profiles[i] & 0xFFU);
            out[14 + 4 * i] = s.profiles[i] == s.profile ? 0x01 : 0x00;
        }
        std::copy_n(out.begin(), std::min(out.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers MODE SENSE (10) page 2Ah: a CD and DVD writer with a tray, C2 pointers, R-W data, a buffer of
    /// 2048 kB, the lock state and two write speeds.
    Result<ScsiStatus> capabilities(std::span<u8> data) {
        BurnerState& s = *state_;
        std::vector<u8> out(8 + 40, 0);
        out[1] = static_cast<u8>(out.size() - 2);
        auto page = std::span<u8>(out).subspan(8);
        page[0] = 0x2A;
        page[1] = 38;
        page[2] = 0x3B;  // CD-R, CD-RW, DVD-ROM, DVD-R and DVD-RAM read.
        page[3] = 0x17;  // CD-R, CD-RW, test write and DVD-R write.
        page[4] = 0x40;  // Multisession.
        page[5] = 0x3F;  // CD-DA commands, accurate stream, R-W, de-interleaved R-W, C2 pointers, ISRC.
        page[6] = static_cast<u8>(0x20 | 0x08 | 0x01 | (s.tray_locked ? 0x02 : 0x00));  // Tray, eject, lock.
        page[12] = 0x08;                                                                // 2048 kB.
        page[28] = 0x1B;  // The write speed that is set: 7056 kB/s (40x CD), 1B90h.
        page[29] = 0x90;
        page[31] = 2;
        page[34] = 0x1B;
        page[35] = 0x90;
        page[38] = 0x0D;
        page[39] = 0xC8;
        std::copy_n(out.begin(), std::min(out.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers REPORT KEY key format 08h (the RPC state). A drive without regions refuses it.
    Result<ScsiStatus> report_key(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        if (!s.regions || (cdb.bytes[10] & 0x3F) != 0x08) {
            return check(5, 0x24);
        }
        std::vector<u8> out(8, 0);
        out[1] = 6;
        const int type = s.region_mask == 0xFF ? 0 : (s.region_changes == 0 ? 3 : (s.region_changes == 1 ? 2 : 1));
        out[4] = static_cast<u8>((type << 6) | (4 << 3) | s.region_changes);
        out[5] = s.region_mask;
        out[6] = 0x01;
        std::copy_n(out.begin(), std::min(out.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers READ FORMAT CAPACITIES: a BD-RE with format types 30h and 31h, and others with no formats.
    Result<ScsiStatus> format_capacities(std::span<u8> data) {
        BurnerState& s = *state_;
        std::vector<u8> out(12, 0);
        const auto put = [&](usize at, u32 value) {
            for (usize i = 0; i < 4; ++i) {
                out[at + i] = static_cast<u8>(value >> (24U - 8U * i));
            }
        };
        put(4, 12219392);
        out[8] = static_cast<u8>(s.bd_formatted ? 0x02 : 0x01);
        out[10] = 0x08;  // Block length 2048.
        if (s.profile == 0x0043) {
            out.resize(28, 0);
            put(12, 11826176);
            out[16] = 0x30 << 2;
            out[19] = 0x00;
            out[18] = 0x30;  // Spare area parameter 3000h.
            put(20, 12219392);
            out[24] = 0x31 << 2;
        }
        out[3] = static_cast<u8>(out.size() - 4);
        std::copy_n(out.begin(), std::min(out.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers READ DISC STRUCTURE format 00h (the physical format of an OTP disc) and format 20h (the layer
    /// boundary). Other formats, and CD media, are refused.
    Result<ScsiStatus> read_disc_structure(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        const bool dual = s.profile == 0x0015 || s.profile == 0x0016 || s.profile == 0x002A || s.profile == 0x002B;
        const auto put = [&](std::vector<u8>& out, usize at, u32 value) {
            for (usize i = 0; i < 4; ++i) {
                out[at + i] = static_cast<u8>(value >> (24U - 8U * i));
            }
        };
        std::vector<u8> out;
        if (s.cd()) {
            return check(5, 0x30, 0x02);
        }
        if (cdb.bytes[7] == 0x00) {
            out.assign(2052, 0);
            out[0] = 0x08;
            out[1] = 0x02;
            out[4] = static_cast<u8>(s.profile == 0x002B ? 0xE1 : s.profile == 0x001B ? 0xA1 : 0x21);
            out[6] = static_cast<u8>(dual ? 0x31 : 0x01);  // Two layers, OTP; or one layer.
            put(out, 8, 0x30000);
            put(out, 12,
                dual ? (~(0x30000U + s.l0_capacity - 1U) & 0x00FFFFFFU)
                     : 0x30000U + static_cast<u32>(s.written_end) - 1U);
            put(out, 16, dual ? 0x30000U + s.l0_capacity - 1U : 0);
        } else if (cdb.bytes[7] == 0x20 && dual) {
            out.assign(12, 0);
            out[1] = 10;
            out[4] = 0x80;
            put(out, 8, s.l0_capacity);
        } else {
            return check(5, 0x24);
        }
        std::copy_n(out.begin(), std::min(out.size(), data.size()), data.begin());
        return ScsiStatus{};
    }

    /// Answers READ (10) from the written 2048-byte sectors, or from the user data of raw 2352-byte data
    /// sectors (bytes 16 to 2063 for Mode 1, 24 to 2071 for Mode 2 Form 1). A sector that was not written,
    /// an audio sector, or a sector in bad_reads fails with a medium error.
    Result<ScsiStatus> read(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        const s32 lba = cdb_lba(cdb);
        const int count = (cdb.bytes[7] << 8) | cdb.bytes[8];
        expect(data.size() == 2048U * static_cast<usize>(count), "READ (10) with a bad data size");
        for (int i = 0; i < count; ++i) {
            auto it = s.sectors.find(lba + i);
            if (it == s.sectors.end() || s.bad_reads.count(lba + i) != 0) {
                return check(3, 0x11);
            }
            const std::vector<u8>& sector = it->second;
            usize from = 0;
            if (sector.size() == 2352 && sector[15] == 1) {
                from = 16;
            } else if (sector.size() == 2352 && sector[15] == 2 && (sector[18] & 0x20) == 0) {
                from = 24;
            } else if (sector.size() != 2048) {
                return check(3, 0x11);
            }
            std::copy_n(sector.begin() + static_cast<ssize>(from), 2048, data.begin() + static_cast<ssize>(i) * 2048);
        }
        return ScsiStatus{};
    }

    /// Takes one WRITE (10): the lead-in is 96 bytes for each sector, the program area 2352 bytes.
    Result<ScsiStatus> write(const Cdb& cdb, std::span<u8> data) {
        BurnerState& s = *state_;
        ++s.write_count;
        if (s.busy_writes > 0 && s.write_count % s.busy_writes == 0) {
            return check(2, 0x04, 0x08);  // The buffer is full: send the command again later.
        }
        const s32 lba = cdb_lba(cdb);
        const int count = (cdb.bytes[7] << 8) | cdb.bytes[8];
        const bool tao = s.mode_page.size() > 2 && (s.mode_page[2] & 0x0F) == 0x01;
        const bool data_blocks = !s.cd() || (s.mode_page.size() > 4 && (s.mode_page[4] & 0x0F) == 0x08);
        expect(tao || data_blocks || !s.cue_sheet.empty(), "WRITE before SEND CUE SHEET");
        expect(!(tao || data_blocks) || !s.track_nwas.empty(), "WRITE before READ TRACK INFORMATION");
        if (!s.writing) {
            s.writing = true;
            s.next_lba = lba;
        }
        expect(lba == s.next_lba,
               "WRITE at LBA " + std::to_string(lba) + " but expected " + std::to_string(s.next_lba));
        bool rw = false;  // The tracks have R-W data when their cue sheet entries have data form 40h.
        for (usize e = 0; e + 8 <= s.cue_sheet.size(); e += 8) {
            const u8 tno = s.cue_sheet[e + 1];
            if ((s.cue_sheet[e] & 0x0F) == 0x01 && tno >= 1 && tno <= 99) {
                rw = rw || (s.cue_sheet[e + 3] & 0xC0) == 0x40;
            }
        }
        const usize size = data_blocks ? 2048 : (lba < -150 ? 96 : (rw ? 2448 : 2352));
        expect(data.size() == size * static_cast<usize>(count), "WRITE with a bad data size");
        if (data_blocks && lba >= 0 && (s.track_starts.empty() || lba != s.written_end)) {
            s.track_starts.push_back(lba);
        }
        for (int i = 0; i < count; ++i) {
            s.sectors[lba + i].assign(data.begin() + static_cast<ssize>(static_cast<usize>(i) * size),
                                      data.begin() + static_cast<ssize>(static_cast<usize>(i + 1) * size));
        }
        s.next_lba = lba + count;
        s.written_end = s.next_lba;
        return ScsiStatus{};
    }

    std::shared_ptr<BurnerState> state_;
};

/// Makes a drive with an emulated writer.
inline Drive make_drive(const std::shared_ptr<BurnerState>& state) {
    return Drive(std::make_unique<EmulatedBurner>(state));
}

}  // namespace dc::cd::test

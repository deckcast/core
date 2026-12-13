// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/image_burn.hpp>
#include <deckcast/cd/mmc.hpp>

#include "burn_internal.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace dc::cd {

namespace {

/// The bytes of one raw sector.
constexpr usize raw_bytes = 2352;

/// The sectors in one WRITE command (61152 bytes, less than 64 KiB).
constexpr s32 sectors_per_write = 26;

/// The 2-second pregap before index 1 of the first track of a session.
constexpr s32 session_pregap = 150;

/// The largest number of tracks on a CD.
constexpr usize max_tracks = 99;

/// Gives the data form that the drive makes all data for (the lead-in and the lead-out of a session).
u8 generated_form(SectorForm form) noexcept {
    switch (form) {
        case SectorForm::audio: return 0x01;
        case SectorForm::mode1: return 0x14;
        case SectorForm::mode2_xa: return 0x24;
        case SectorForm::mode2_formless: return 0x34;
    }
    return 0x01;
}

/// Adds one 8-byte cue sheet entry with an absolute time from an LBA.
void add_entry(std::vector<u8>& out, u8 ctl_adr, u8 track, u8 index, u8 data_form, s32 lba) {
    // The absolute time is binary minutes, seconds and frames. LBA 0 is 00:02:00.
    const s32 raw = lba < -150 ? lba + 450150 : lba + 150;
    out.insert(out.end(), {ctl_adr, track, index, data_form, 0x00, static_cast<u8>(raw / 4500),
                           static_cast<u8>((raw / 75) % 60), static_cast<u8>(raw % 75)});
}

/// Gives the control nibble of a track (upper 4 bits of the CTL/ADR byte).
u8 control_nibble(const RawTrack& track) noexcept {
    auto control = static_cast<u8>(track.control & 0x0FU);
    if (track.form != SectorForm::audio) {
        control = static_cast<u8>((control | 0x04U) & 0x06U);  // A data track has no pre-emphasis.
    }
    return static_cast<u8>(control << 4U);
}

/// Tells if a text has only the characters A-Z and 0-9.
bool isrc_characters(const std::string& text) {
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
}

/// Sets the Write Parameters page of one session: SAO, test write, BUFE, multi-session, data block
/// type 0 (raw 2352 bytes) and the session format.
Result<void> set_session_parameters(Drive& drive, const ImageBurnOptions& options, bool next_session,
                                    u8 session_format) {
    return detail::change_write_page(drive, [&](std::span<u8> page) -> Result<void> {
        if (page.size() < 16U || (page[0] & 0x3FU) != 0x05) {
            return fail(ErrorCode::invalid_argument, "The data is not a Write Parameters mode page");
        }
        page[0] = static_cast<u8>(page[0] & 0x3FU);  // Clear PS.
        auto byte2 = static_cast<u8>((page[2] & 0x80U) | static_cast<u8>(WriteType::session_at_once));
        if (options.burn.test_write) {
            byte2 = static_cast<u8>(byte2 | 0x10U);
        }
        if (options.burn.underrun_protection) {
            byte2 = static_cast<u8>(byte2 | 0x40U);
        }
        page[2] = byte2;
        page[3] = next_session ? 0xC0 : 0x00;        // Multi-session, FP 0, Copy 0, track mode 0.
        page[4] = static_cast<u8>(page[4] & 0xF0U);  // Data block type 0: raw 2352 bytes.
        page[8] = session_format;                    // 00h, 10h or 20h.
        return {};
    });
}

/// Writes the sectors of one session, from its write start to the end of its last track.
Result<void> write_session(Drive& drive, const RawSession& session, const RawSectorSource& source,
                           const ImageBurnOptions& options, const std::function<bool(s32)>& advance) {
    const s32 first = session_write_start(session);
    const s32 end = session.tracks.back().end;
    const s32 held = session.tracks.front().pregap;
    std::vector<u8> buffer(static_cast<usize>(sectors_per_write) * raw_bytes);
    for (s32 lba = first; lba < end;) {
        const s32 count = std::min(sectors_per_write, end - lba);
        auto part = std::span<u8>(buffer).first(static_cast<usize>(count) * raw_bytes);
        // The sectors before the pregap of the first track of the session are zeros; the image does not hold them.
        const s32 zeros = std::clamp(held - lba, 0, count);
        std::fill_n(part.begin(), static_cast<usize>(zeros) * raw_bytes, u8{0});
        if (zeros < count) {
            auto filled = source(lba + zeros, part.subspan(static_cast<usize>(zeros) * raw_bytes));
            if (!filled.ok()) {
                return filled;
            }
        }
        auto written = detail::write_sectors(drive, lba, static_cast<u16>(count), part, options.burn);
        if (!written.ok()) {
            return written;
        }
        lba += count;
        if (!advance(count)) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
    }
    return {};
}

}  // namespace

/// Gives the data form of a sector form in the cue sheet.
u8 data_form_of(SectorForm form) noexcept {
    switch (form) {
        case SectorForm::audio: return 0x00;
        case SectorForm::mode1: return 0x11;
        case SectorForm::mode2_xa: return 0x21;
        case SectorForm::mode2_formless: return 0x31;
    }
    return 0x00;
}

/// Checks a layout.
Result<void> validate_raw_layout(const RawDiscLayout& layout) {
    if (layout.sessions.empty()) {
        return fail(ErrorCode::invalid_argument, "The image has no session");
    }
    usize tracks = 0;
    s32 previous_end = 0;
    for (usize s = 0; s < layout.sessions.size(); ++s) {
        const RawSession& session = layout.sessions[s];
        const std::string name = "Session " + std::to_string(s + 1);
        if (session.tracks.empty()) {
            return fail(ErrorCode::invalid_argument, name + " has no track");
        }
        if (s == 0 && session.tracks.front().start < 0) {
            return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
        }
        if (s > 0 && session_write_start(session) <= previous_end) {
            return fail(ErrorCode::invalid_argument, name + " does not start after the session before it");
        }
        for (usize t = 0; t < session.tracks.size(); ++t) {
            const RawTrack& track = session.tracks[t];
            const std::string track_name = "Track " + std::to_string(tracks + t + 1);
            if (track.pregap > track.start || track.start >= track.end) {
                return fail(ErrorCode::invalid_argument, track_name + " has a bad pregap, start or end");
            }
            if (t > 0 && track.pregap != session.tracks[t - 1].end) {
                return fail(ErrorCode::invalid_argument,
                            track_name + " does not start at the end of the track before it");
            }
            s32 last = track.start;
            for (s32 index : track.indexes) {
                if (index <= last || index >= track.end) {
                    return fail(ErrorCode::invalid_argument,
                                track_name + " has an index outside the track or out of order");
                }
                last = index;
            }
            if (!track.isrc.empty() && (track.isrc.size() != 12 || !isrc_characters(track.isrc))) {
                return fail(ErrorCode::invalid_argument, track_name + " has a bad ISRC");
            }
        }
        tracks += session.tracks.size();
        previous_end = session.tracks.back().end;
    }
    if (tracks > max_tracks) {
        return fail(ErrorCode::invalid_argument, "The image has more than 99 tracks");
    }
    if (!layout.mcn.empty() && (layout.mcn.size() != 13 || !std::all_of(layout.mcn.begin(), layout.mcn.end(),
                                                                        [](char c) { return c >= '0' && c <= '9'; }))) {
        return fail(ErrorCode::invalid_argument, "The catalogue number must have 13 digits");
    }
    return {};
}

/// Gives the first sector that the writer writes for a session.
s32 session_write_start(const RawSession& session) noexcept {
    if (session.tracks.empty()) {
        return 0;
    }
    const RawTrack& first = session.tracks.front();
    return std::min(first.pregap, first.start - session_pregap);
}

/// Makes the cue sheet of one session.
std::vector<u8> make_session_cue_sheet(const RawSession& session, int first_track, const std::string& mcn) {
    std::vector<u8> out;
    if (session.tracks.empty()) {
        return out;
    }
    const RawTrack& first = session.tracks.front();
    // The lead-in: the drive makes all data, with the control and the form of the first track.
    out.insert(out.end(),
               {static_cast<u8>(control_nibble(first) | 0x01U), 0, 0, generated_form(first.form), 0, 0, 0, 0});
    // The catalogue number: two entries with ADR 2, with the digits as ASCII. It is in the first session only.
    if (first_track == 1 && mcn.size() == 13) {
        out.push_back(0x02);
        out.insert(out.end(), mcn.begin(), mcn.begin() + 7);
        out.push_back(0x02);
        out.insert(out.end(), mcn.begin() + 7, mcn.end());
        out.push_back(0x00);
    }
    for (usize t = 0; t < session.tracks.size(); ++t) {
        const RawTrack& track = session.tracks[t];
        const auto number = static_cast<u8>(first_track + static_cast<int>(t));
        const u8 control = control_nibble(track);
        const u8 form = data_form_of(track.form);
        if (track.isrc.size() == 12) {
            for (usize from : {usize{0}, usize{6}}) {
                out.push_back(static_cast<u8>(control | 0x03U));
                out.push_back(number);
                out.insert(out.end(), track.isrc.begin() + static_cast<ssize>(from),
                           track.isrc.begin() + static_cast<ssize>(from + 6));
            }
        }
        const auto ctl_adr = static_cast<u8>(control | 0x01U);
        if (t == 0) {
            add_entry(out, ctl_adr, number, 0x00, form, session_write_start(session));
        } else if (track.pregap < track.start) {
            add_entry(out, ctl_adr, number, 0x00, form, track.pregap);
        }
        add_entry(out, ctl_adr, number, 0x01, form, track.start);
        for (usize i = 0; i < track.indexes.size(); ++i) {
            add_entry(out, ctl_adr, number, static_cast<u8>(i + 2), form, track.indexes[i]);
        }
    }
    const RawTrack& last = session.tracks.back();
    add_entry(out, static_cast<u8>(control_nibble(last) | 0x01U), 0xAA, 0x01, generated_form(last.form), last.end);
    return out;
}

/// Writes an image one session at a time.
Result<void> write_image_disc(Drive& drive, const RawDiscLayout& layout, const RawSectorSource& source,
                              const ImageBurnOptions& options, const BurnProgress& progress) {
    auto valid = validate_raw_layout(layout);
    if (!valid.ok()) {
        return valid;
    }
    if (!source) {
        return fail(ErrorCode::invalid_argument, "The image write needs a sector source");
    }
    auto ready = drive.ready();
    if (!ready.ok()) {
        return ready;
    }
    auto info = drive.read_disc_information();
    if (!info.ok()) {
        return info.error();
    }
    if (info.value().status != DiscStatus::empty) {
        return fail(ErrorCode::conflict, "The disc is not blank");
    }
    if (layout.sessions.back().tracks.back().end > info.value().last_lead_out) {
        return fail(ErrorCode::invalid_argument, "The image is larger than the capacity of the disc");
    }

    s32 total = 0;
    for (const RawSession& session : layout.sessions) {
        total += session.tracks.back().end - session_write_start(session);
    }
    s32 done = 0;
    const auto advance = [&](s32 count) {
        done += count;
        return !progress || progress(static_cast<f64>(done) / static_cast<f64>(total));
    };

    // Some drives do not support SET CD SPEED for writing. They then write at their own speed.
    (void)drive.run(set_cd_speed_cdb(0xFFFF, options.burn.write_kbps), {}, DataDirection::none);

    int first_track = 1;
    for (usize s = 0; s < layout.sessions.size(); ++s) {
        const RawSession& session = layout.sessions[s];
        const bool next_session = options.keep_open || s + 1 < layout.sessions.size();
        auto set = set_session_parameters(drive, options, next_session, session.disc_type);
        if (!set.ok()) {
            return set;
        }
        if (s > 0) {
            auto track = detail::track_information(drive, invisible_track);
            if (!track.ok()) {
                return track.error();
            }
            if (!track.value().next_writable_valid) {
                return fail(ErrorCode::parse, "The drive gave no valid next writable address");
            }
            const s32 expected = session.tracks.front().start;
            if (track.value().next_writable != expected) {
                return fail(ErrorCode::conflict, "The drive puts session " + std::to_string(s + 1) + " at LBA " +
                                                     std::to_string(track.value().next_writable) +
                                                     ", but the image has it at LBA " + std::to_string(expected));
            }
        }
        auto cue = make_session_cue_sheet(session, first_track, layout.mcn);
        auto sent = drive.run(send_cue_sheet_cdb(static_cast<u32>(cue.size())), cue, DataDirection::to_device);
        if (!sent.ok()) {
            return sent.error();
        }
        auto written = write_session(drive, session, source, options, advance);
        // The drive writes the lead-in and the lead-out and closes the session after SYNCHRONIZE CACHE.
        // Send it also after a failure, so that the drive stops the write.
        auto synced = detail::sync_and_wait(drive, options.burn);
        if (!written.ok()) {
            return written;
        }
        if (!synced.ok()) {
            return synced;
        }
        first_track += static_cast<int>(session.tracks.size());
    }
    if (progress) {
        (void)progress(1.0);
    }
    return {};
}

}  // namespace dc::cd

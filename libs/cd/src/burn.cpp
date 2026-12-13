// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/burn.hpp>

#include "burn_internal.hpp"

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace dc::cd {

namespace {

/// The sectors of the pregap of track 1, which the writer writes as silence.
constexpr s32 first_pregap = 150;

/// The audio sectors in one WRITE command (61152 bytes, less than 64 KiB).
constexpr s32 audio_sectors_per_write = 26;

/// The lead-in sectors in one WRITE command (96 bytes each).
constexpr s32 lead_in_sectors_per_write = 600;

/// Gives the control bits of a track for the CTL/ADR byte: pre-emphasis and copy permitted.
u8 control_of(const BurnTrack& track) noexcept {
    u8 control = 0x00;
    if (track.pre_emphasis) {
        control = static_cast<u8>(control | 0x10U);
    }
    if (track.copy_permitted) {
        control = static_cast<u8>(control | 0x20U);
    }
    return control;
}

/// Adds one 8-byte cue sheet entry with an absolute time from an LBA.
void add_entry(std::vector<u8>& out, u8 ctl_adr, u8 track, u8 index, u8 data_form, s32 lba) {
    // The absolute time is binary minutes, seconds and frames. LBA 0 is 00:02:00; the lead-in
    // (negative LBAs) is from 90:00:00.
    const s32 raw = lba < -150 ? lba + 450150 : lba + 150;
    out.insert(out.end(), {ctl_adr, track, index, data_form, 0x00, static_cast<u8>(raw / 4500),
                           static_cast<u8>((raw / 75) % 60), static_cast<u8>(raw % 75)});
}

/// Tells if the text has only the characters of the predicate.
template <class Predicate>
bool all_of_text(const std::string& text, Predicate predicate) {
    return std::all_of(text.begin(), text.end(), [&](char c) { return predicate(static_cast<unsigned char>(c)); });
}

/// Tells if a sense means that the drive is busy and that a retry can succeed: not ready with
/// ASC 04h (for example ASCQ 07h "operation in progress" and 08h "long write in progress").
bool busy(const Sense& sense) noexcept {
    return sense.key == 2 && sense.asc == 0x04;
}

/// Gives the audio stream with the write offset: a delay line for positive offsets, and skipped
/// bytes at the start and silence at the end for negative offsets.
class OffsetSource {
public:
    /// Makes the stream for a source, an offset in samples and the length of the stream in bytes.
    OffsetSource(const BurnSource& source, int offset, usize total)
        : source_(source),
          offset_bytes_(static_cast<usize>(std::abs(offset)) * 4),
          positive_(offset > 0),
          total_(total) {
        if (positive_) {
            pending_.assign(offset_bytes_, 0);
        }
    }

    /// Fills the next bytes of the stream.
    Result<void> fill(std::span<u8> out) {
        if (positive_) {
            return fill_delayed(out);
        }
        if (!skipped_ && offset_bytes_ > 0) {
            skipped_ = true;
            std::vector<u8> skip(offset_bytes_);
            auto read = source_(skip);
            if (!read.ok()) {
                return read;
            }
            read_ += offset_bytes_;
        }
        const usize available = total_ > read_ ? std::min(out.size(), total_ - read_) : 0;
        if (available > 0) {
            auto read = source_(out.first(available));
            if (!read.ok()) {
                return read;
            }
            read_ += available;
        }
        std::fill(out.begin() + static_cast<ssize>(available), out.end(), u8{0});
        return {};
    }

private:
    /// Fills the next bytes for a positive offset: the pending bytes, then the new bytes.
    Result<void> fill_delayed(std::span<u8> out) {
        buffer_.resize(out.size());
        auto read = source_(buffer_);
        if (!read.ok()) {
            return read;
        }
        pending_.insert(pending_.end(), buffer_.begin(), buffer_.end());
        std::copy_n(pending_.begin(), out.size(), out.begin());
        pending_.erase(pending_.begin(), pending_.begin() + static_cast<ssize>(out.size()));
        return {};
    }

    const BurnSource& source_;
    usize offset_bytes_;
    bool positive_;
    usize total_;
    usize read_{0};
    bool skipped_{false};
    std::vector<u8> pending_;
    std::vector<u8> buffer_;
};

/// Sends WRITE (10). While the drive is busy (its buffer is full), it waits and sends the command again.
Result<void> write_sectors(Drive& drive, s32 lba, u16 count, std::span<u8> data, const BurnOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        auto status = drive.run(write10_cdb(lba, count), data, DataDirection::to_device, std::chrono::seconds(60));
        if (status.ok()) {
            return {};
        }
        if (!busy(drive.last_sense()) || std::chrono::steady_clock::now() - start > options.busy_timeout) {
            return status.error();
        }
        std::this_thread::sleep_for(options.poll_interval);
    }
}

/// Waits until the drive is ready after a background operation (TEST UNIT READY gives GOOD).
Result<void> wait_until_ready(Drive& drive, const BurnOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        auto status = drive.run(test_unit_ready_cdb(), {}, DataDirection::none);
        if (status.ok()) {
            return {};
        }
        if (!busy(drive.last_sense())) {
            return status.error();
        }
        if (std::chrono::steady_clock::now() - start > options.finish_timeout) {
            return fail(ErrorCode::io, "The drive did not become ready in time");
        }
        std::this_thread::sleep_for(options.poll_interval);
    }
}

/// Reads the Write Parameters mode page, lets edit change it (from byte 0 of the page) and sends it back.
Result<void> change_write_page(Drive& drive, const std::function<Result<void>(std::span<u8>)>& edit) {
    std::vector<u8> sense(8 + 8 + 64);
    auto status = drive.run(mode_sense10_cdb(0x05, static_cast<u16>(sense.size())), sense, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    const usize descriptors = (usize{sense[6]} << 8U) | sense[7];
    const usize at = 8 + descriptors;
    if (at + 2 > sense.size()) {
        return fail(ErrorCode::parse, "The Write Parameters mode page is missing");
    }
    const usize length = std::min<usize>(sense[at + 1] + 2U, sense.size() - at);
    std::vector<u8> select(8, 0);  // The mode parameter header: all fields 0 for MODE SELECT.
    select.insert(select.end(), sense.begin() + static_cast<ssize>(at),
                  sense.begin() + static_cast<ssize>(at + length));
    auto applied = edit(std::span<u8>(select).subspan(8));
    if (!applied.ok()) {
        return applied;
    }
    status = drive.run(mode_select10_cdb(static_cast<u16>(select.size())), select, DataDirection::to_device);
    if (!status.ok()) {
        return status.error();
    }
    return {};
}

/// Sets the Write Parameters mode page of an audio disc.
Result<void> set_write_parameters(Drive& drive, const WriteParameters& parameters) {
    return change_write_page(drive, [&](std::span<u8> page) { return apply_write_parameters(page, parameters); });
}

/// Writes the parts of the disc after the cue sheet: the lead-in, the pregap of track 1 and the audio.
Result<void> write_data(Drive& drive, const DiscLayout& layout, const std::vector<u8>& lead_in, s32 lead_in_start,
                        const BurnSource& source, const BurnSource& subcode, const BurnOptions& options,
                        const BurnProgress& progress) {
    const usize block = sector_bytes + (layout.rw_subcode ? subcode_bytes : 0);
    const s32 audio_sectors = layout_sectors(layout);
    const s32 lead_in_sectors = lead_in.empty() ? 0 : -first_pregap - lead_in_start;
    const f64 total = static_cast<f64>(lead_in_sectors + first_pregap + audio_sectors);
    s32 done = 0;
    auto report = [&] { return !progress || progress(static_cast<f64>(done) / total); };

    // The CD-TEXT lead-in: 96 bytes of R-W sub-channel for each sector, repeated.
    std::vector<u8> buffer;
    const usize lead_in_count = lead_in.size() / 96;
    for (s32 s = 0; s < lead_in_sectors;) {
        if (!report()) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        const s32 count = std::min(lead_in_sectors_per_write, lead_in_sectors - s);
        buffer.resize(static_cast<usize>(count) * 96);
        for (s32 i = 0; i < count; ++i) {
            const usize from = (static_cast<usize>(s + i) % lead_in_count) * 96;
            std::copy_n(lead_in.begin() + static_cast<ssize>(from), 96, buffer.begin() + static_cast<ssize>(i) * 96);
        }
        auto written = write_sectors(drive, lead_in_start + s, static_cast<u16>(count), buffer, options);
        if (!written.ok()) {
            return written;
        }
        s += count;
        done += count;
    }

    // The pregap of track 1: silence, and no sub-channel data.
    buffer.assign(static_cast<usize>(audio_sectors_per_write) * block, 0);
    for (s32 s = 0; s < first_pregap;) {
        const s32 count = std::min(audio_sectors_per_write, first_pregap - s);
        auto part = std::span<u8>(buffer).first(static_cast<usize>(count) * block);
        auto written = write_sectors(drive, -first_pregap + s, static_cast<u16>(count), part, options);
        if (!written.ok()) {
            return written;
        }
        s += count;
        done += count;
    }

    // The audio stream from LBA 0. With R-W data, each sector is 2352 bytes of audio, then 96 bytes of R-W data.
    OffsetSource stream(source, options.write_offset, static_cast<usize>(audio_sectors) * sector_bytes);
    std::vector<u8> audio;
    std::vector<u8> sub;
    for (s32 lba = 0; lba < audio_sectors;) {
        if (!report()) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        const s32 count = std::min(audio_sectors_per_write, audio_sectors - lba);
        const auto sectors = static_cast<usize>(count);
        auto part = std::span<u8>(buffer).first(sectors * block);
        if (layout.rw_subcode) {
            audio.resize(sectors * sector_bytes);
            sub.resize(sectors * subcode_bytes);
            auto filled = stream.fill(audio);
            if (!filled.ok()) {
                return filled;
            }
            auto sub_filled = subcode(sub);
            if (!sub_filled.ok()) {
                return sub_filled;
            }
            for (usize i = 0; i < sectors; ++i) {
                std::copy_n(audio.begin() + static_cast<ssize>(i * sector_bytes), sector_bytes,
                            part.begin() + static_cast<ssize>(i * block));
                std::copy_n(sub.begin() + static_cast<ssize>(i * subcode_bytes), subcode_bytes,
                            part.begin() + static_cast<ssize>(i * block + sector_bytes));
            }
        } else {
            auto filled = stream.fill(part);
            if (!filled.ok()) {
                return filled;
            }
        }
        auto written = write_sectors(drive, lba, static_cast<u16>(count), part, options);
        if (!written.ok()) {
            return written;
        }
        lba += count;
        done += count;
    }
    return {};
}

/// Checks that the drive has a blank disc with space for the layout, and gives its disc information.
Result<DiscInformation> check_blank_disc(Drive& drive, const DiscLayout& layout) {
    auto ready = drive.ready();
    if (!ready.ok()) {
        return ready.error();
    }
    auto info = drive.read_disc_information();
    if (!info.ok()) {
        return info.error();
    }
    if (info.value().status != DiscStatus::empty) {
        return fail(ErrorCode::conflict, "The disc is not blank");
    }
    if (layout_sectors(layout) > info.value().last_lead_out) {
        return fail(ErrorCode::invalid_argument, "The audio is longer than the capacity of the disc");
    }
    return info;
}

/// Finishes a write: SYNCHRONIZE CACHE, then a wait until the drive is ready. A busy drive is not an error.
Result<void> sync_and_wait(Drive& drive, const BurnOptions& options) {
    auto synced = drive.run(synchronize_cache_cdb(true), {}, DataDirection::none, std::chrono::seconds(120));
    if (!synced.ok() && !busy(drive.last_sense())) {
        return synced.error();
    }
    return wait_until_ready(drive, options);
}

/// Gives the track information of a track: invisible_track gives the next track to write.
Result<TrackInformation> track_information(Drive& drive, u32 track) {
    std::vector<u8> data(36);
    auto status =
        drive.run(read_track_information_cdb(track, static_cast<u16>(data.size())), data, DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    return parse_track_information(data);
}

/// Gives the next writable address of the invisible track.
Result<s32> next_writable_address(Drive& drive) {
    std::vector<u8> data(36);
    auto status = drive.run(read_track_information_cdb(invisible_track, static_cast<u16>(data.size())), data,
                            DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    auto info = parse_track_information(data);
    if (!info.ok()) {
        return info.error();
    }
    if (!info.value().next_writable_valid) {
        return fail(ErrorCode::parse, "The drive gave no valid next writable address");
    }
    return info.value().next_writable;
}

}  // namespace

namespace detail {

/// Tells if a sense means that the drive is busy.
bool busy(const Sense& sense) noexcept {
    return dc::cd::busy(sense);
}

/// Sends WRITE (10), and sends it again while the drive is busy.
Result<void> write_sectors(Drive& drive, s32 lba, u16 count, std::span<u8> data, const BurnOptions& options) {
    return dc::cd::write_sectors(drive, lba, count, data, options);
}

/// Waits until the drive is ready.
Result<void> wait_until_ready(Drive& drive, const BurnOptions& options) {
    return dc::cd::wait_until_ready(drive, options);
}

/// Sends SYNCHRONIZE CACHE and waits until the drive is ready.
Result<void> sync_and_wait(Drive& drive, const BurnOptions& options) {
    return dc::cd::sync_and_wait(drive, options);
}

/// Changes the Write Parameters mode page.
Result<void> change_write_page(Drive& drive, const std::function<Result<void>(std::span<u8>)>& edit) {
    return dc::cd::change_write_page(drive, edit);
}

/// Gives the track information of a track.
Result<TrackInformation> track_information(Drive& drive, u32 track) {
    return dc::cd::track_information(drive, track);
}

}  // namespace detail

/// Checks a layout.
Result<void> validate_layout(const DiscLayout& layout) {
    if (layout.tracks.empty() || layout.tracks.size() > 99) {
        return fail(ErrorCode::invalid_argument, "A disc needs 1 to 99 tracks");
    }
    if (!layout.mcn.empty() &&
        (layout.mcn.size() != 13 || !all_of_text(layout.mcn, [](unsigned char c) { return std::isdigit(c) != 0; }))) {
        return fail(ErrorCode::invalid_argument, "The catalogue number must have 13 digits");
    }
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        const std::string name = "Track " + std::to_string(t + 1);
        if (track.sectors < 300) {
            return fail(ErrorCode::invalid_argument, name + " is shorter than 4 seconds");
        }
        if (track.pregap < 0 || (t == 0 && track.pregap != 0)) {
            return fail(ErrorCode::invalid_argument, name + " has a bad pregap");
        }
        if (track.indexes.size() > 98) {
            return fail(ErrorCode::invalid_argument, name + " has more than 99 indexes");
        }
        s32 previous = 0;
        for (const s32 index : track.indexes) {
            if (index <= previous || index >= track.sectors) {
                return fail(ErrorCode::invalid_argument,
                            name + " has an index that is not in order or not in the track");
            }
            previous = index;
        }
        if (!track.isrc.empty() && (track.isrc.size() != 12 || !all_of_text(track.isrc, [](unsigned char c) {
                                        return std::isdigit(c) != 0 || (c >= 'A' && c <= 'Z');
                                    }))) {
            return fail(ErrorCode::invalid_argument, name + " has an ISRC that is not 12 characters A-Z and 0-9");
        }
    }
    if (layout.cd_text) {
        auto packs = encode_cd_text(*layout.cd_text);
        if (!packs.ok()) {
            return packs.error();
        }
    }
    return {};
}

/// Gives the number of sectors of the audio stream.
s32 layout_sectors(const DiscLayout& layout) noexcept {
    s32 total = 0;
    for (const BurnTrack& track : layout.tracks) {
        total += track.pregap + track.sectors;
    }
    return total;
}

/// Gives the LBA of index 1 of each track.
std::vector<s32> layout_track_starts(const DiscLayout& layout) {
    std::vector<s32> starts;
    s32 lba = 0;
    for (const BurnTrack& track : layout.tracks) {
        lba += track.pregap;
        starts.push_back(lba);
        lba += track.sectors;
    }
    return starts;
}

/// Makes the cue sheet of SEND CUE SHEET.
std::vector<u8> make_cue_sheet(const DiscLayout& layout, std::optional<s32> cd_text_lead_in) {
    std::vector<u8> out;
    const u8 first_control = layout.tracks.empty() ? 0 : control_of(layout.tracks.front());
    // The lead-in. Data form 01h: the drive makes the audio data. With CD-TEXT, 41h: the program also
    // sends the R-W sub-channel data, from the start of the lead-in.
    if (cd_text_lead_in) {
        add_entry(out, static_cast<u8>(first_control | 0x01U), 0x00, 0x00, 0x41, *cd_text_lead_in);
    } else {
        out.insert(out.end(), {static_cast<u8>(first_control | 0x01U), 0, 0, 0x01, 0, 0, 0, 0});
    }
    // The catalogue number: two entries with ADR 2, with the digits as ASCII.
    if (layout.mcn.size() == 13) {
        out.push_back(0x02);
        out.insert(out.end(), layout.mcn.begin(), layout.mcn.begin() + 7);
        out.push_back(0x02);
        out.insert(out.end(), layout.mcn.begin() + 7, layout.mcn.end());
        out.push_back(0x00);
    }
    // Data form 00h: the program sends 2352 bytes of audio for each sector. With R-W sub-channel
    // data, 40h: the program also sends 96 bytes of packed R-W data.
    const u8 data_form = layout.rw_subcode ? 0x40 : 0x00;
    const auto starts = layout_track_starts(layout);
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        const auto number = static_cast<u8>(t + 1);
        const u8 control = control_of(track);
        // The ISRC: two entries with ADR 3, with the characters as ASCII.
        if (track.isrc.size() == 12) {
            const auto isrc_entry = [&](usize from) {
                out.push_back(static_cast<u8>(control | 0x03U));
                out.push_back(number);
                out.insert(out.end(), track.isrc.begin() + static_cast<ssize>(from),
                           track.isrc.begin() + static_cast<ssize>(from + 6));
            };
            isrc_entry(0);
            isrc_entry(6);
        }
        const auto ctl_adr = static_cast<u8>(control | 0x01U);
        if (t == 0) {
            add_entry(out, ctl_adr, number, 0x00, data_form, -first_pregap);
        } else if (track.pregap > 0) {
            add_entry(out, ctl_adr, number, 0x00, data_form, starts[t] - track.pregap);
        }
        add_entry(out, ctl_adr, number, 0x01, data_form, starts[t]);
        for (usize i = 0; i < track.indexes.size(); ++i) {
            add_entry(out, ctl_adr, number, static_cast<u8>(i + 2), data_form, starts[t] + track.indexes[i]);
        }
    }
    const u8 last_control = layout.tracks.empty() ? 0 : control_of(layout.tracks.back());
    add_entry(out, static_cast<u8>(last_control | 0x01U), 0xAA, 0x01, 0x01, layout_sectors(layout));
    return out;
}

/// Writes an audio disc at once.
Result<void> write_disc(Drive& drive, const DiscLayout& layout, const BurnSource& source, const BurnOptions& options,
                        const BurnProgress& progress) {
    return write_disc(drive, layout, source, BurnSource{}, options, progress);
}

/// Writes an audio disc at once with R-W sub-channel data in the program area.
Result<void> write_disc(Drive& drive, const DiscLayout& layout, const BurnSource& source, const BurnSource& subcode,
                        const BurnOptions& options, const BurnProgress& progress) {
    if (layout.rw_subcode != static_cast<bool>(subcode)) {
        return fail(ErrorCode::invalid_argument, "A subcode source is needed exactly when the layout has R-W subcode");
    }
    auto valid = validate_layout(layout);
    if (!valid.ok()) {
        return valid;
    }
    if (std::abs(options.write_offset) > max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset is too large");
    }
    auto info = check_blank_disc(drive, layout);
    if (!info.ok()) {
        return info.error();
    }
    std::vector<u8> lead_in;
    const s32 lead_in_start = info.value().lead_in_start;
    if (layout.cd_text) {
        if (lead_in_start >= -first_pregap) {
            return fail(ErrorCode::parse, "The drive gave no lead-in start for the CD-TEXT");
        }
        lead_in = cd_text_lead_in(encode_cd_text(*layout.cd_text).value());
    }

    // Some drives do not support SET CD SPEED for writing. They then write at their own speed.
    (void)drive.run(set_cd_speed_cdb(0xFFFF, options.write_kbps), {}, DataDirection::none);

    WriteParameters parameters;
    parameters.test_write = options.test_write;
    parameters.underrun_protection = options.underrun_protection;
    parameters.raw_subchannel_blocks = layout.cd_text.has_value() || layout.rw_subcode;
    auto set = set_write_parameters(drive, parameters);
    if (!set.ok()) {
        return set;
    }
    auto cue = make_cue_sheet(layout, layout.cd_text ? std::optional<s32>(lead_in_start) : std::nullopt);
    auto sent = drive.run(send_cue_sheet_cdb(static_cast<u32>(cue.size())), cue, DataDirection::to_device);
    if (!sent.ok()) {
        return sent.error();
    }

    auto written = write_data(drive, layout, lead_in, lead_in_start, source, subcode, options, progress);
    // The drive writes the lead-out and closes the session after SYNCHRONIZE CACHE. Send it also after
    // a failure, so that the drive stops the write.
    auto synced = drive.run(synchronize_cache_cdb(true), {}, DataDirection::none, std::chrono::seconds(120));
    if (!written.ok()) {
        (void)wait_until_ready(drive, options);
        return written;
    }
    if (!synced.ok() && !busy(drive.last_sense())) {
        return synced.error();
    }
    auto finished = wait_until_ready(drive, options);
    if (!finished.ok()) {
        return finished;
    }
    if (progress) {
        (void)progress(1.0);
    }
    return {};
}

/// Checks a layout for track at once.
Result<void> validate_tao_layout(const DiscLayout& layout) {
    auto valid = validate_layout(layout);
    if (!valid.ok()) {
        return valid;
    }
    if (layout.cd_text || layout.rw_subcode) {
        return fail(ErrorCode::invalid_argument, "Track at once cannot write CD-TEXT or R-W subcode");
    }
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        const std::string name = "Track " + std::to_string(t + 1);
        if (!track.indexes.empty()) {
            return fail(ErrorCode::invalid_argument, name + " has indexes, which track at once cannot write");
        }
        if (t > 0 && track.pregap != first_pregap) {
            return fail(ErrorCode::invalid_argument, name + " needs a pregap of 150 sectors for track at once");
        }
    }
    return {};
}

/// Writes an audio disc track at once.
Result<void> write_disc_tao(Drive& drive, const DiscLayout& layout, const BurnSource& source,
                            const BurnOptions& options, const BurnProgress& progress) {
    auto valid = validate_tao_layout(layout);
    if (!valid.ok()) {
        return valid;
    }
    if (std::abs(options.write_offset) > max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset is too large");
    }
    auto info = check_blank_disc(drive, layout);
    if (!info.ok()) {
        return info.error();
    }
    // Some drives do not support SET CD SPEED for writing. They then write at their own speed.
    (void)drive.run(set_cd_speed_cdb(0xFFFF, options.write_kbps), {}, DataDirection::none);

    const s32 audio_sectors = layout_sectors(layout);
    OffsetSource stream(source, options.write_offset, static_cast<usize>(audio_sectors) * sector_bytes);
    std::vector<u8> buffer(static_cast<usize>(audio_sectors_per_write) * sector_bytes);
    s32 done = 0;
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        WriteParameters parameters;
        parameters.write_type = WriteType::track_at_once;
        parameters.test_write = options.test_write;
        parameters.underrun_protection = options.underrun_protection;
        parameters.pre_emphasis = track.pre_emphasis;
        parameters.copy_permitted = track.copy_permitted;
        parameters.mcn = layout.mcn;
        parameters.isrc = track.isrc;
        auto set = set_write_parameters(drive, parameters);
        if (!set.ok()) {
            return set;
        }
        // The drive writes the pregap as silence. Read the pregap of the stream and do not write it.
        for (s32 s = 0; s < track.pregap;) {
            const s32 count = std::min(audio_sectors_per_write, track.pregap - s);
            auto skipped = stream.fill(std::span<u8>(buffer).first(static_cast<usize>(count) * sector_bytes));
            if (!skipped.ok()) {
                return skipped;
            }
            s += count;
            done += count;
        }
        auto nwa = next_writable_address(drive);
        if (!nwa.ok()) {
            return nwa.error();
        }
        for (s32 s = 0; s < track.sectors;) {
            if (progress && !progress(static_cast<f64>(done) / static_cast<f64>(audio_sectors))) {
                (void)sync_and_wait(drive, options);
                return fail(ErrorCode::conflict, "The write was cancelled");
            }
            const s32 count = std::min(audio_sectors_per_write, track.sectors - s);
            auto part = std::span<u8>(buffer).first(static_cast<usize>(count) * sector_bytes);
            auto filled = stream.fill(part);
            if (!filled.ok()) {
                (void)sync_and_wait(drive, options);
                return filled;
            }
            auto written = write_sectors(drive, nwa.value() + s, static_cast<u16>(count), part, options);
            if (!written.ok()) {
                (void)sync_and_wait(drive, options);
                return written;
            }
            s += count;
            done += count;
        }
        // SYNCHRONIZE CACHE writes the rest of the buffer and ends the track.
        auto ended = sync_and_wait(drive, options);
        if (!ended.ok()) {
            return ended;
        }
    }
    // Close the session: the drive writes the TOC in the lead-in, and the lead-out.
    auto closed = drive.run(close_track_session_cdb(CloseFunction::session, 0, true), {}, DataDirection::none,
                            std::chrono::seconds(120));
    if (!closed.ok() && !busy(drive.last_sense())) {
        return closed.error();
    }
    auto finished = wait_until_ready(drive, options);
    if (!finished.ok()) {
        return finished;
    }
    if (progress) {
        (void)progress(1.0);
    }
    return {};
}

/// Erases a CD-RW and waits until the drive is ready.
Result<void> blank_disc(Drive& drive, BlankType type, const BurnOptions& options) {
    auto ready = drive.ready();
    if (!ready.ok()) {
        return ready;
    }
    auto info = drive.read_disc_information();
    if (!info.ok()) {
        return info.error();
    }
    if (!info.value().erasable) {
        return fail(ErrorCode::unsupported, "The disc is not a CD-RW");
    }
    auto status = drive.run(blank_cdb(type, true), {}, DataDirection::none, std::chrono::seconds(120));
    if (!status.ok()) {
        return status.error();
    }
    return wait_until_ready(drive, options);
}

}  // namespace dc::cd

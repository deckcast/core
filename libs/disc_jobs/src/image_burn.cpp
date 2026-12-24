// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/disc_jobs/data_burn.hpp>
#include <deckcast/disc_jobs/image_burn.hpp>

#include <algorithm>
#include <span>

namespace dc::disc_jobs {

namespace {

/// The sectors in one read of the verification.
constexpr s32 kVerifyBlock = 26;

/// Gives the sector form of a track of an image.
cd::SectorForm form_of(const fs::ImageTrack& track, u8 disc_type) {
    switch (track.mode) {
        case fs::TrackMode::audio: return cd::SectorForm::audio;
        case fs::TrackMode::mode1: return cd::SectorForm::mode1;
        case fs::TrackMode::mode2:
            return disc_type == 0x10 || disc_type == 0x20 ? cd::SectorForm::mode2_xa : cd::SectorForm::mode2_formless;
    }
    return cd::SectorForm::audio;
}

/// Gives the offset of the 2048 bytes of user data in a raw data sector, or 0 for a sector without
/// them (a Mode 2 Form 2 sector, or a sector that is not Mode 1 or Mode 2).
usize user_data_offset(std::span<const u8> sector) {
    if (sector[15] == 1) {
        return 16;
    }
    if (sector[15] == 2 && (sector[18] & 0x20U) == 0) {
        return 24;
    }
    return 0;
}

}  // namespace

/// Gives the route of a file.
Result<BurnRoute> burn_route(const std::filesystem::path& file) {
    if (is_data_image_name(file)) {
        return BurnRoute::data;
    }
    const auto format = fs::detect_image_format(file);
    if (format == fs::ImageFormat::unknown) {
        return fail(ErrorCode::invalid_argument, "This file is not a CUE sheet or a disc image");
    }
    if (format != fs::ImageFormat::cue || lower_extension(file) != ".cue") {
        return BurnRoute::image;
    }
    auto image = fs::open_disc_image(file);
    if (!image.ok()) {
        // A CUE sheet with WAVE, FLAC or MP3 files is an audio sheet: dc_fs does not decode them.
        return image.error().code == ErrorCode::unsupported ? Result<BurnRoute>(BurnRoute::audio_cue)
                                                            : Result<BurnRoute>(image.error());
    }
    const auto& layout = image.value()->layout();
    const bool data = std::any_of(layout.tracks.begin(), layout.tracks.end(),
                                  [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
    return data || layout.sessions.size() > 1 ? BurnRoute::image : BurnRoute::audio_cue;
}

/// Makes the layout of the writer from the layout of an image.
cd::RawDiscLayout raw_layout_of(const fs::DiscLayout& layout, bool has_subchannel, std::vector<std::string>& notes) {
    cd::RawDiscLayout raw;
    raw.mcn = layout.catalog;
    for (const auto& session : layout.sessions) {
        cd::RawSession out;
        out.disc_type = session.disc_type;
        for (const auto& track : layout.tracks) {
            if (track.session != session.number) {
                continue;
            }
            cd::RawTrack t;
            t.form = form_of(track, session.disc_type);
            t.control = static_cast<u8>(track.control & 0x0FU);
            t.pregap = track.pregap;
            t.start = track.start;
            t.end = track.end;
            t.indexes = track.indexes;
            t.isrc = track.isrc;
            out.tracks.push_back(std::move(t));
        }
        raw.sessions.push_back(std::move(out));
    }
    if (!layout.cd_text.empty()) {
        notes.emplace_back("The CD-TEXT of the image is not written.");
    }
    if (has_subchannel) {
        notes.emplace_back("The sub-channel of the image is not written: the drive makes the P and Q channels.");
    }
    return raw;
}

/// Opens a disc image and checks its layout.
Result<ImageBurnInfo> read_burn_image(const std::filesystem::path& file) {
    auto opened = fs::open_disc_image(file);
    if (!opened.ok()) {
        return opened.error();
    }
    ImageBurnInfo info;
    info.file = file;
    info.format = fs::to_string(fs::detect_image_format(file));
    info.layout = opened.value()->layout();
    auto valid = cd::validate_raw_layout(raw_layout_of(info.layout, opened.value()->has_subchannel(), info.notes));
    if (!valid.ok()) {
        return valid.error();
    }
    return info;
}

/// Gives the name of the mode of a track for a table.
std::string burn_track_mode(const fs::ImageTrack& track, const fs::DiscLayout& layout) {
    const auto session = layout.session_index(track.session);
    const u8 disc_type = session ? layout.sessions[*session].disc_type : 0;
    switch (form_of(track, disc_type)) {
        case cd::SectorForm::audio: return "Audio";
        case cd::SectorForm::mode1: return "Mode 1";
        case cd::SectorForm::mode2_xa: return disc_type == 0x10 ? "Mode 2 (CD-i)" : "Mode 2 (XA)";
        case cd::SectorForm::mode2_formless: return "Mode 2";
    }
    return "Audio";
}

/// Verifies the data tracks of the disc in the drive against the image.
Result<DataVerify> verify_image_disc(cd::Drive& drive, fs::DiscImage& image, const JobControl& control) {
    const auto& layout = image.layout();
    s64 total = 0;
    for (const auto& track : layout.tracks) {
        total += track.mode == fs::TrackMode::audio ? 0 : track.end - track.start;
    }
    DataVerifier verifier(drive);
    std::vector<u8> raw(static_cast<usize>(kVerifyBlock) * cd::sector_bytes);
    s64 done = 0;
    for (const auto& track : layout.tracks) {
        if (track.mode == fs::TrackMode::audio) {
            continue;
        }
        for (s32 lba = track.start; lba < track.end; lba += kVerifyBlock) {
            if (control.cancelled()) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            control.report(static_cast<f64>(done) / static_cast<f64>(total));
            const s32 count = std::min(kVerifyBlock, track.end - lba);
            const auto sectors = static_cast<usize>(count);
            const auto part = std::span<u8>(raw).first(sectors * cd::sector_bytes);
            if (auto read = image.read_raw(lba, static_cast<u32>(count), part); !read.ok()) {
                return read.error();
            }
            verifier.read(lba, sectors);
            for (usize i = 0; i < sectors; ++i) {
                const auto sector = std::span<const u8>(part).subspan(i * cd::sector_bytes, cd::sector_bytes);
                // READ (10) does not give Mode 2 Form 2 sectors.
                if (const usize offset = user_data_offset(sector); offset != 0) {
                    verifier.compare(i, sector.subspan(offset, cd::data_sector_bytes));
                }
            }
            done += count;
        }
    }
    control.report(1.0);
    return verifier.finish();
}

/// Opens the image and puts its facts in the report.
Result<void> ImageBurnJob::prepare(const JobControl& /*control*/) {
    auto opened = fs::open_disc_image(file_);
    if (!opened.ok()) {
        return opened.error();
    }
    image_ = std::move(opened).value();
    report().format = fs::to_string(fs::detect_image_format(file_));
    layout_ = raw_layout_of(image_->layout(), image_->has_subchannel(), report().notes);
    if (auto valid = cd::validate_raw_layout(layout_); !valid.ok()) {
        return valid;
    }
    report().sessions = static_cast<int>(layout_.sessions.size());
    report().tracks = static_cast<int>(image_->layout().tracks.size());
    report().sectors = layout_.sessions.back().tracks.back().end;
    return {};
}

/// Writes the raw sectors of the image.
Result<void> ImageBurnJob::write_copy(const JobControl& /*control*/, const cd::BurnProgress& on_write) {
    cd::ImageBurnOptions options;
    options.burn = burn_options(settings());
    options.keep_open = settings().keep_open;
    const auto source = [this](s32 first, std::span<u8> out) {
        return image_->read_raw(first, static_cast<u32>(out.size() / cd::sector_bytes), out);
    };
    return cd::write_image_disc(drive(), layout_, source, options, on_write);
}

/// Compares the data tracks.
Result<void> ImageBurnJob::verify_copy(const JobControl& control) {
    auto checked = verify_image_disc(drive(), *image_, control);
    if (!checked.ok()) {
        return checked.error();
    }
    report().verified.push_back(std::move(checked).value());
    return {};
}

/// Gives one line for an image burn.
std::string describe_image_burn(const ImageBurnReport& report, int asked, bool test_write) {
    return std::string(test_write ? "Simulated " : "Wrote ") + std::to_string(report.copies) + " of " +
           std::to_string(asked) + " disc(s): " + report.format + ", " + std::to_string(report.sessions) +
           (report.sessions == 1 ? " session, " : " sessions, ") + std::to_string(report.tracks) +
           (report.tracks == 1 ? " track, " : " tracks, ") + cd::format_sector_time(report.sectors);
}

}  // namespace dc::disc_jobs

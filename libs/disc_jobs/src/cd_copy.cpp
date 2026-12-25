// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/text_format.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/disc_jobs/cd_copy.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>

#include "file_stream.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// The name of the BIN file of the image.
constexpr const char* kBinName = "copy.bin";

/// The name of the CUE sheet of the image.
constexpr const char* kCueName = "copy.cue";

/// The name of the R-W data of the image.
constexpr const char* kCdgName = "copy.cdg";

/// The space that the image keeps free in the folder, for the CUE sheet and the file system.
constexpr u64 kSpareBytes = 16U * 1024U * 1024U;

/// Gives the text of a CD-TEXT entry of the first block, or an empty text.
const cd::CdTextEntry* text_entry(const cd::DiscLayout& layout, std::optional<usize> track) {
    if (!layout.cd_text || layout.cd_text->blocks.empty()) {
        return nullptr;
    }
    const auto& block = layout.cd_text->blocks.front();
    if (!track) {
        return &block.album;
    }
    return *track < block.tracks.size() ? &block.tracks[*track] : nullptr;
}

/// The error texts of an image file that is too short.
constexpr const char* kShortAudio = "The image file is shorter than the disc";
constexpr const char* kShortSubcode = "The R-W data of the image is shorter than the disc";

/// Opens a file of the image to read it.
Result<std::ifstream> open_image_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the image file " + file.string());
    }
    return in;
}

/// Gives the error of a failed step, with one text for all the steps when the copy was cancelled.
Error step_error(const Error& error, const JobControl& control) {
    return error.code == ErrorCode::conflict && control.cancelled()
               ? Error{ErrorCode::conflict, "The copy was cancelled"}
               : error;
}

}  // namespace

/// Compares the free space of the folder with the bytes and the spare bytes.
Result<void> check_temp_space(const std::filesystem::path& folder, u64 bytes) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        return fail(ErrorCode::not_found, "The temporary folder " + folder.string() + " does not exist");
    }
    const auto space = std::filesystem::space(folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the free space of " + folder.string());
    }
    if (space.available < bytes + kSpareBytes) {
        return fail(ErrorCode::conflict, "The temporary folder has " + format_size(space.available) +
                                             " free, and the image of the disc needs " + format_size(bytes));
    }
    return {};
}

/// Puts each track with its indexes in one BINARY file, from LBA 0.
formats::CueSheet copy_cue_sheet(const cd::DiscLayout& layout, const std::string& bin_name) {
    formats::CueSheet sheet;
    sheet.catalog = layout.mcn;
    if (const auto* album = text_entry(layout, std::nullopt)) {
        sheet.title = album->title;
        sheet.performer = album->performer;
        sheet.songwriter = album->songwriter;
    }
    formats::CueFile file;
    file.path = bin_name;
    file.type = "BINARY";
    const auto starts = cd::layout_track_starts(layout);
    for (usize t = 0; t < layout.tracks.size(); ++t) {
        const auto& track = layout.tracks[t];
        formats::CueTrack cue;
        cue.number = static_cast<int>(t + 1);
        cue.isrc = track.isrc;
        if (track.copy_permitted) {
            cue.flags.emplace_back("DCP");
        }
        if (track.pre_emphasis) {
            cue.flags.emplace_back("PRE");
        }
        if (const auto* text = text_entry(layout, t)) {
            cue.title = text->title;
            cue.performer = text->performer;
            cue.songwriter = text->songwriter;
        }
        const auto start = static_cast<u32>(starts[t]);
        if (track.pregap > 0) {
            cue.indexes.push_back(formats::CueIndex{0, start - static_cast<u32>(track.pregap), std::nullopt});
        }
        cue.indexes.push_back(formats::CueIndex{1, start, std::nullopt});
        int number = 2;
        for (const s32 index : track.indexes) {
            cue.indexes.push_back(formats::CueIndex{number++, start + static_cast<u32>(index), std::nullopt});
        }
        file.tracks.push_back(std::move(cue));
    }
    sheet.files.push_back(std::move(file));
    return sheet;
}

/// Scans the layout, checks the space, and reads the audio stream into the BIN file.
Result<CopyImage> read_copy_image(const CopySource& source, const CopySettings& settings, const JobControl& control) {
    if (source.reader == nullptr || !source.q) {
        return fail(ErrorCode::invalid_argument, "The copy needs a reader and the Q sub-channel of the disc");
    }
    const auto part = [&](f64 from, f64 to) -> cd::CopyProgress {
        return [step = control.part(from, to)](f64 p) {
            step.report(p);
            return !step.cancelled();
        };
    };
    CopyImage image;
    auto layout = cd::scan_layout(source.toc, source.q, settings.scan, part(0.0, 0.1));
    if (!layout.ok()) {
        return step_error(layout.error(), control);
    }
    image.layout = std::move(layout.value());
    if (settings.cd_text && source.cd_text && !source.cd_text->blocks.empty()) {
        // CD-TEXT that does not fit the layout is left out.
        image.layout.cd_text = source.cd_text;
        if (!cd::validate_layout(image.layout).ok()) {
            image.layout.cd_text.reset();
        }
    }
    if (auto valid = cd::validate_layout(image.layout); !valid.ok()) {
        return valid.error();
    }
    std::optional<CdgFormat> cdg;
    if (settings.cdg && source.raw != nullptr) {
        cdg = detect_cdg(*source.raw, source.toc);
        if (cdg && !cdg->graphics()) {
            cdg.reset();
        }
    }
    const s32 sectors = cd::layout_sectors(image.layout);
    const u64 bytes = static_cast<u64>(sectors) * (cd::sector_bytes + (cdg ? cd::subcode_bytes : 0));
    if (auto space = check_temp_space(settings.temp_dir, bytes); !space.ok()) {
        return space.error();
    }

    image.bin = settings.temp_dir / kBinName;
    image.cue = settings.temp_dir / kCueName;
    {
        std::ofstream out(image.bin, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write the image file " + image.bin.string());
        }
        auto rip = cd::rip_disc(
            *source.reader, source.toc, settings.rip,
            [&out](std::span<const u8> data) -> Result<void> {
                out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                return out ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image file");
            },
            part(0.1, cdg ? 0.8 : 1.0));
        if (!rip.ok()) {
            out.close();
            remove_copy_image(image);
            return step_error(rip.error(), control);
        }
        image.rip = std::move(rip.value());
        out.close();
        if (!out) {
            remove_copy_image(image);
            return fail(ErrorCode::io, "Cannot write the image file " + image.bin.string());
        }
    }
    if (cdg) {
        // One track file for the whole disc, from LBA 0, in the order of the audio stream.
        image.cdg = settings.temp_dir / kCdgName;
        const TrackFile whole{0, 1, 0, sectors, 0, 0};
        const std::filesystem::path outputs[] = {image.cdg};
        CdgSettings with;
        with.overwrite = true;
        auto ripped = rip_cdg(
            *source.raw, source.toc, *cdg, std::span<const TrackFile>(&whole, 1), outputs, with,
            [graphics = control.part(0.8, 1.0)](usize, f64 p) { graphics.report(p); }, control.cancel_flag());
        if (!ripped.ok()) {
            remove_copy_image(image);
            return step_error(ripped.error(), control);
        }
        image.layout.rw_subcode = true;
    }
    image.cue_sheet = copy_cue_sheet(image.layout, kBinName);
    if (auto written = formats::write_cue(image.cue, image.cue_sheet); !written.ok()) {
        remove_copy_image(image);
        return written.error();
    }
    return image;
}

/// Reads the TOC, the CD-TEXT and the audio of a drive to an image.
Result<CopyImage> read_drive_image(cd::Drive& drive, const CopySettings& settings, const JobControl& control) {
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    auto toc = drive.read_best_toc();
    if (!toc.ok()) {
        return toc.error();
    }
    CopySource from;
    from.toc = std::move(toc.value());
    from.q = cd::drive_q_source(drive);
    cd::DriveReader reader(drive, settings.rip.use_c2);
    from.reader = &reader;
    from.raw = &reader;
    if (settings.cd_text) {
        if (auto text = drive.read_cd_text(); text.ok()) {
            from.cd_text = std::move(text.value());
        }
    }
    return read_copy_image(from, settings, control);
}

/// Removes the files, and ignores errors.
void remove_copy_image(const CopyImage& image) noexcept {
    std::error_code ec;
    std::filesystem::remove(image.bin, ec);
    std::filesystem::remove(image.cue, ec);
    if (!image.cdg.empty()) {
        std::filesystem::remove(image.cdg, ec);
        std::filesystem::remove(midi_file_for(image.cdg), ec);
    }
}

/// Checks the write offset.
Result<void> CopyWriteJob::prepare(const JobControl& /*control*/) {
    if (auto good = check_write_offset(settings().write_offset); !good.ok()) {
        return good;
    }
    report().image = image_;
    return {};
}

/// Opens the image files again for each disc.
Result<void> CopyWriteJob::write_copy(const JobControl& /*control*/, const cd::BurnProgress& on_write) {
    auto audio = open_image_file(image_.bin);
    if (!audio.ok()) {
        return audio.error();
    }
    const auto options = burn_options(settings(), settings().write_offset);
    const auto stream = file_stream(audio.value(), kShortAudio);
    if (image_.cdg.empty()) {
        return cd::write_disc(drive(), image_.layout, stream, options, on_write);
    }
    auto subcode = open_image_file(image_.cdg);
    if (!subcode.ok()) {
        return subcode.error();
    }
    return cd::write_disc(drive(), image_.layout, stream, file_stream(subcode.value(), kShortSubcode), options,
                          on_write);
}

/// Reads the disc without C2 pointers and compares it with the BIN file.
Result<void> CopyWriteJob::verify_copy(const JobControl& control) {
    auto audio = open_image_file(image_.bin);
    if (!audio.ok()) {
        return audio.error();
    }
    cd::DriveReader reader(drive(), false);
    auto checked =
        verify_against(reader, image_.layout, file_stream(audio.value(), kShortAudio), settings().verify_with, control);
    if (!checked.ok()) {
        return checked.error();
    }
    report().verified.push_back(std::move(checked).value());
    return {};
}

/// Reads the source drive to the image, writes the copies, and removes the image.
Result<CopyReport> CdCopyJob::execute(const JobControl& control) {
    // Stop before the long read when the write cannot start.
    if (auto good = check_burn_settings(settings_); !good.ok()) {
        return good.error();
    }
    if (auto good = check_write_offset(settings_.write_offset); !good.ok()) {
        return good.error();
    }
    auto image = read_drive_image(source_, settings_, control.part(0.0, 0.5));
    if (!image.ok()) {
        return image.error();
    }
    cd::Drive& writer = target_ != nullptr ? *target_ : source_;
    auto report =
        CopyWriteJob(writer, image.value(), settings_, target_ == nullptr, next_disc_).run(control.part(0.5, 1.0));
    if (!settings_.keep_image) {
        remove_copy_image(image.value());
    }
    if (report.ok()) {
        report.value().kept = settings_.keep_image;
    }
    return report;
}

}  // namespace dc::disc_jobs

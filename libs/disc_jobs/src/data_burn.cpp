// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/base/text_format.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/disc_jobs/data_burn.hpp>
#include <deckcast/disc_jobs/dvd_layer_break.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include "file_stream.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>

namespace dc::disc_jobs {

/// Checks the size of the file and reads the ISO 9660 label.
Result<DataImage> read_data_image(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return fail(ErrorCode::not_found, "The image file " + file.string() + " does not exist");
    }
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the size of " + file.string());
    }
    if (bytes == 0 || bytes % cd::data_sector_bytes != 0) {
        return fail(ErrorCode::invalid_argument,
                    file.filename().string() + " is not a whole number of 2048-byte sectors");
    }
    DataImage image;
    image.file = file;
    image.sectors = static_cast<s64>(bytes / cd::data_sector_bytes);
    if (auto source = fs::FileSource::open(file, static_cast<u32>(cd::data_sector_bytes)); source.ok()) {
        if (fs::has_iso9660(*source.value())) {
            image.iso9660 = true;
            if (auto volume = fs::open_iso9660(*source.value()); volume.ok()) {
                image.label = volume.value().info().label;
                image.dvd_layer_break =
                    static_cast<s32>(dvd_video_layer_break(volume.value(), static_cast<u64>(image.sectors)));
            }
        }
    }
    return image;
}

/// Closes the disc and lets the drive pick the write type: track at once with Mode 1 on a CD.
void apply_mp3_disc_preset(DataBurnSettings& settings) {
    settings.keep_appendable = false;
    settings.mode = cd::DataWriteMode::automatic;
}

/// Compares the extension with .iso and .udf.
bool is_data_image_name(const std::filesystem::path& file) {
    std::string extension = lower_extension(file);
    return extension == ".iso" || extension == ".udf";
}

/// Reads the facts of the image into the report.
Result<void> DataBurnJob::prepare(const JobControl& /*control*/) {
    auto image = read_data_image(file_);
    if (!image.ok()) {
        return image.error();
    }
    report().image = std::move(image).value();
    return {};
}

/// Puts half on each layer only for a disc that takes a layer break. A DVD-Video image has its own break.
s32 DataBurnJob::layer_break_for_disc() {
    if (settings().layer_break != kBalancedLayerBreak) {
        return settings().layer_break;
    }
    auto current = drive().current_profile();
    if (!current.ok() || !cd::takes_layer_break(current.value())) {
        return 0;
    }
    const DataImage& image = report().image;
    return image.dvd_layer_break > 0 ? image.dvd_layer_break : cd::balanced_layer_break(image.sectors);
}

/// Opens the file again for each disc and writes its sectors.
Result<void> DataBurnJob::write_copy(const JobControl& /*control*/, const cd::BurnProgress& on_write) {
    cd::DataBurnOptions options;
    options.burn = burn_options(settings());
    options.mode = settings().mode;
    options.keep_appendable = settings().keep_appendable;
    options.layer_break = layer_break_for_disc();
    std::ifstream in(file_, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the image file " + file_.string());
    }
    auto written = cd::write_data_disc(drive(), report().image.sectors, file_stream(in, "Cannot read the image file"),
                                       options, on_write);
    if (!written.ok()) {
        return written.error();
    }
    report().discs.push_back(written.value());
    return {};
}

/// Compares the sectors from the start of the last write.
Result<void> DataBurnJob::verify_copy(const JobControl& control) {
    auto checked = verify_data_disc(drive(), file_, report().discs.back().start, report().image.sectors, control);
    if (!checked.ok()) {
        return checked.error();
    }
    report().verified.push_back(std::move(checked).value());
    return {};
}

/// Compares the sectors in blocks.
Result<DataVerify> verify_data_disc(cd::Drive& drive, const std::filesystem::path& file, s32 start, s64 sectors,
                                    const JobControl& control) {
    constexpr s64 kBlock = cd::data_sectors_per_write;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the image file " + file.string());
    }
    const auto next = file_stream(in, "Cannot read the image file");
    DataVerifier verifier(drive);
    std::vector<u8> image(static_cast<usize>(kBlock) * cd::data_sector_bytes);
    for (s64 done = 0; done < sectors; done += kBlock) {
        if (control.cancelled()) {
            return fail(ErrorCode::conflict, "The verification was cancelled");
        }
        control.report(static_cast<f64>(done) / static_cast<f64>(sectors));
        const auto count = static_cast<usize>(std::min(kBlock, sectors - done));
        const auto part = std::span<u8>(image).first(count * cd::data_sector_bytes);
        if (auto read = next(part); !read.ok()) {
            return read.error();
        }
        verifier.read(start + static_cast<s32>(done), count);
        for (usize i = 0; i < count; ++i) {
            verifier.compare(i, part.subspan(i * cd::data_sector_bytes, cd::data_sector_bytes));
        }
    }
    control.report(1.0);
    return verifier.finish();
}

/// Names the media, the size, the start and the state of the disc.
std::string describe_data_disc(const cd::DataBurnReport& disc, bool test_write) {
    std::string state;
    if (test_write) {
        state = "simulated";
    } else if (disc.model == cd::WriteModel::overwrite) {
        state = disc.formatted ? "formatted and written" : "written";
    } else {
        state = disc.appendable ? "appendable" : "closed";
    }
    return std::string(cd::profile_name(disc.profile)) + ": " +
           format_size(static_cast<u64>(disc.sectors) * cd::data_sector_bytes) + " at LBA " +
           std::to_string(disc.start) + ", " + state +
           (disc.layer_break > 0 ? ", layer break at sector " + std::to_string(disc.layer_break) : "");
}

}  // namespace dc::disc_jobs

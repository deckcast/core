// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_image_convert: converts a disc image to another container.
//
// Usage: dc_image_convert IMAGE OUTPUT [CHECKSUMS]
// The extension of OUTPUT selects the container. CHECKSUMS is a list such as "md5,sha256", or "all". The program
// writes the paths of the output files, one on each line. The standard error stream gets the parts that the output
// does not keep.

#include <deckcast/base/path.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>

#include <cstdio>
#include <string>

namespace {

/// Writes an error message and gives the exit code.
int refuse(const std::string& message) {
    std::fprintf(stderr, "dc_image_convert: %s\n", message.c_str());
    return 1;
}

}  // namespace

/// Reads the arguments and runs one ImageConvertJob.
int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) {
        return refuse("Usage: dc_image_convert IMAGE OUTPUT [CHECKSUMS]");
    }
    dc::fs_jobs::ImageConvertSettings settings;
    settings.input = argv[1];
    settings.output = argv[2];
    const auto format = dc::fs_jobs::image_output_from_path(settings.output);
    if (!format) {
        return refuse("The extension of the output is not a disc image");
    }
    settings.format = *format;
    if (argc == 4) {
        const auto kinds = dc::fs_jobs::parse_checksum_list(argv[3]);
        if (!kinds.ok()) {
            return refuse(kinds.error().message);
        }
        settings.checksums = kinds.value();
    }
    const auto report = dc::fs_jobs::ImageConvertJob(settings).run();
    if (!report.ok()) {
        return refuse(report.error().message);
    }
    for (const auto& loss : report.value().plan.losses) {
        std::fprintf(stderr, "%s\n", loss.c_str());
    }
    for (const auto* files : {&report.value().files, &report.value().checksum_files}) {
        for (const auto& file : *files) {
            std::printf("%s\n", dc::path_to_utf8(file).c_str());
        }
    }
    return 0;
}

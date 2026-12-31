// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Decodes the raw capture of a LaserDisc (the picture, the analogue sound and the digital track) or of a VHS or S-VHS
/// tape (the picture). The result is a set of files that open_capture() reads. See docs/modules/analog.md for the
/// method.

#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/rf_source.hpp>
#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace dc::analog {

/// The media that the decoder knows.
enum class RfMedium : u8 {
    laserdisc,  ///< A LaserDisc.
    vhs,        ///< A VHS tape.
    svhs,       ///< An S-VHS tape.
};

/// Gives the name of a medium, for example "S-VHS".
[[nodiscard]] const char* to_string(RfMedium medium) noexcept;

/// What a short test of a raw capture found.
struct RfFacts {
    RfMedium medium{RfMedium::laserdisc};
    VideoSystem system{VideoSystem::other};  ///< NTSC, PAL or PAL-M. other means that there is no known signal.
    bool digital{false};                     ///< The disc has a digital track.
    f64 detail{0.0};                         ///< The boost of the fine detail that gives a correct colour burst.
};

/// Examines a short part in the middle of a raw capture and gives the facts.
/// It fails with the errors of the source.
[[nodiscard]] Result<RfFacts> examine_rf(RfSource& source);

/// The settings of an RfDecode.
struct RfDecodeOptions {
    std::optional<RfMedium> medium;          ///< The medium. No value finds it.
    VideoSystem system{VideoSystem::other};  ///< NTSC, PAL or PAL-M. other finds the system.
    /// The NTSC tape has the speed LP. In this speed, the recorder does not make the burst two times stronger. The
    /// signal does not show the difference between LP and the other speeds.
    bool long_play{false};
    f64 start{0.0};                   ///< The seconds of the capture to go over.
    std::optional<f64> length;        ///< The seconds to decode. No value decodes to the end.
    std::optional<f64> detail;        ///< A fixed boost of the fine detail. No value uses the colour burst.
    bool sound{true};                 ///< Write the analogue sound of a disc. A tape has it on other tracks.
    bool digital{true};               ///< Write the digital track if the disc has one.
    std::string decoder{"DeckCast"};  ///< The name of the program for the metadata.
    usize threads{0};                 ///< The threads. 0 uses the number of the hardware.
    bool overwrite{false};            ///< Replace files that exist.
};

/// The result of an RfDecode.
struct RfDecodeReport {
    RfMedium medium{RfMedium::laserdisc};
    VideoSystem system{VideoSystem::other};
    u64 fields{0};                ///< The fields of the set.
    u64 lost_fields{0};           ///< The fields whose vertical pulses were not readable.
    u64 dropouts{0};              ///< The weak parts of the signal.
    bool sound{false};            ///< The set has an analogue sound.
    bool digital{false};          ///< The set has a digital track.
    f64 noise_db{0.0};            ///< The signal-to-noise ratio of the blanking level, in dB.
    f64 seconds{0.0};             ///< The length of the capture that was decoded.
    std::filesystem::path video;  ///< The .tbc file.
};

/// Decodes a raw capture to a set of files.
class RfDecode final : public Job<RfDecodeReport> {
public:
    /// Makes the task.
    /// @param source   The capture. It must live longer than the task, and nothing else can read it at the same time.
    /// @param base     The path of the set without an extension. The task makes base.tbc and base.tbc.db. For a disc it
    ///                 also makes base.pcm and, if the disc has a digital track, base.efm. For a tape it makes
    ///                 base_chroma.tbc.
    /// @param options  The settings.
    RfDecode(RfSource& source, std::filesystem::path base, RfDecodeOptions options)
        : source_(source), base_(std::move(base)), options_(std::move(options)) {}

protected:
    /// See Job::execute(). It fails with unsupported when the capture has no known signal.
    [[nodiscard]] Result<RfDecodeReport> execute(const JobControl& control) override;

private:
    RfSource& source_;
    std::filesystem::path base_;
    RfDecodeOptions options_;
};

}  // namespace dc::analog

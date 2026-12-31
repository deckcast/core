// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/export.hpp>
#include <deckcast/analog/sound.hpp>
#include <deckcast/base/thread_pool.hpp>

#include <algorithm>
#include <future>
#include <memory>
#include <thread>
#include <vector>

namespace dc::analog {

namespace {

/// Changes a range to the frames that the capture has.
/// It fails with invalid_argument for an empty range.
Result<FrameRange> clip(const FrameRange& range, u64 frames) {
    if (range.first >= frames || range.count == 0) {
        return fail(ErrorCode::invalid_argument, "The range has no frames of the capture");
    }
    return FrameRange{range.first, std::min(range.count, frames - range.first)};
}

/// Opens the sounds of a video export.
Result<std::vector<std::unique_ptr<SoundSource>>> open_sounds(const Capture& capture, const VideoExportOptions& options,
                                                              u64 first) {
    std::vector<std::unique_ptr<SoundSource>> out;
    if (options.digital_sound) {
        auto track = examine_digital_track(capture);
        if (!track) {
            return track.error();
        }
        if (track.value().present && !track.value().data) {
            auto sound = open_digital_sound(capture, first);
            if (!sound) {
                return sound.error();
            }
            out.push_back(std::move(sound).value());
        }
    }
    for (usize i = 0; options.analogue_sound && i < capture.files().sound.size(); ++i) {
        auto sound = open_analogue_sound(capture, i, first);
        if (!sound) {
            return sound.error();
        }
        out.push_back(std::move(sound).value());
    }
    return out;
}

}  // namespace

/// Decodes a group of frames on all threads, then writes the group in order with its sound.
Result<VideoExportReport> VideoExport::execute(const JobControl& control) {
    auto clipped = clip(options_.range, capture_.info().frames);
    if (!clipped) {
        return clipped.error();
    }
    const FrameRange range = clipped.value();
    auto opened = open_sounds(capture_, options_, range.first);
    if (!opened) {
        return opened.error();
    }
    const auto sounds = std::move(opened).value();
    auto part = outputs().add(file_, options_.overwrite);
    if (!part) {
        return part.error();
    }

    /// One frame on its way from the capture to the file. Each slot has its own decoder, so the threads share nothing.
    struct Slot {
        CompositeFrame frame;
        media::VideoPicture picture;
        std::unique_ptr<ColourDecoder> decoder;
        std::future<ColourReport> report;
    };
    const usize threads = options_.threads > 0 ? options_.threads : std::max(1U, std::thread::hardware_concurrency());
    std::vector<Slot> slots(threads + 1);
    for (Slot& slot : slots) {
        slot.decoder = std::make_unique<ColourDecoder>(capture_.info(), options_.colour);
    }

    const SystemTraits& traits = traits_of(capture_.info().system);
    media::VideoWriterOptions settings;
    settings.kind = options_.kind;
    settings.width = slots.front().decoder->width();
    settings.height = slots.front().decoder->height();
    settings.rate_num = traits.rate_num;
    settings.rate_den = traits.rate_den;
    settings.pixel_aspect = traits.pixel_aspect * (capture_.info().widescreen ? 4.0 / 3.0 : 1.0);
    // The first field has the even rows of a frame, and the first row of the picture is not even for 525 lines.
    settings.top_field_first = traits.first_active_row % 2 == 0;
    settings.lines_525 = traits.frame_lines == 525;
    settings.threads = static_cast<int>(threads);
    for (const auto& sound : sounds) {
        settings.sound.push_back({sound->rate(), sound->channels(), sound->bits(), sound->name()});
    }
    auto created = media::VideoWriter::create(part.value(), settings);
    if (!created) {
        return created.error();
    }
    const auto writer = std::move(created).value();

    VideoExportReport report;
    report.sound_tracks = sounds.size();
    std::vector<f32> samples;
    // Writes the picture of a slot and the sound of the same frame.
    const auto finish = [&](Slot& slot) -> Result<void> {
        const ColourReport colour = slot.report.get();
        report.grey_frames += colour.colour ? 0 : 1;
        report.dropouts += slot.frame.dropouts.size();
        ++report.frames;
        if (auto done = writer->write_picture(slot.picture); !done) {
            return done;
        }
        for (usize i = 0; i < sounds.size(); ++i) {
            if (auto done = sounds[i]->read_frame(samples); !done) {
                return done;
            }
            if (auto done = writer->write_sound(i, samples); !done) {
                return done;
            }
        }
        control.report(report.frames, range.count);
        return control.check();
    };
    // The pool is after the slots, so its threads stop before the slots go away.
    ThreadPool pool(threads);
    for (u64 i = 0; i < range.count; ++i) {
        Slot& slot = slots[static_cast<usize>(i % slots.size())];
        if (slot.report.valid()) {
            if (auto done = finish(slot); !done) {
                return done.error();
            }
        }
        if (auto done = capture_.read(range.first + i, slot.frame); !done) {
            return done.error();
        }
        slot.report = pool.submit([&slot] { return slot.decoder->decode(slot.frame, slot.picture); });
    }
    for (u64 i = range.count; i < range.count + slots.size(); ++i) {
        Slot& slot = slots[static_cast<usize>(i % slots.size())];
        if (slot.report.valid()) {
            if (auto done = finish(slot); !done) {
                return done.error();
            }
        }
    }
    if (auto done = writer->finish(); !done) {
        return done.error();
    }
    return report;
}

/// Copies the sound frame by frame to the encoder.
Result<SoundExportReport> SoundExport::execute(const JobControl& control) {
    auto clipped = clip(options_.range, capture_.info().frames);
    if (!clipped) {
        return clipped.error();
    }
    const FrameRange range = clipped.value();
    auto opened = options_.digital ? open_digital_sound(capture_, range.first)
                                   : open_analogue_sound(capture_, options_.index, range.first);
    if (!opened) {
        return opened.error();
    }
    const auto sound = std::move(opened).value();
    auto part = outputs().add(file_, options_.overwrite);
    if (!part) {
        return part.error();
    }
    media::EncoderOptions settings;
    settings.codec = options_.codec;
    settings.sample_rate = sound->rate();
    settings.channels = sound->channels();
    settings.bits_per_sample = sound->bits();
    auto created = media::Encoder::create(part.value(), settings);
    if (!created) {
        return created.error();
    }
    SoundExportReport report;
    std::vector<f32> samples;
    for (u64 i = 0; i < range.count; ++i) {
        if (auto go = control.check(); !go) {
            return go.error();
        }
        if (auto done = sound->read_frame(samples); !done) {
            return done.error();
        }
        if (auto done = created.value()->write(samples); !done) {
            return done.error();
        }
        report.samples += samples.size() / sound->channels();
        control.report(i + 1, range.count);
    }
    if (auto done = created.value()->finish(); !done) {
        return done.error();
    }
    return report;
}

}  // namespace dc::analog

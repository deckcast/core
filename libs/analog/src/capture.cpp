// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/disc_codes.hpp>
#include <deckcast/base/path.hpp>

#include "metadata.hpp"
#include "sample_file.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <system_error>

namespace dc::analog {

namespace {

namespace stdfs = std::filesystem;
using detail::LevelMap;
using detail::SampleFile;

/// The line of the first code (line 16) in a field, from 0.
constexpr u32 kFirstCodeLine = 15;

/// Tells if a file exists.
bool is_file(const stdfs::path& file) {
    std::error_code error;
    return stdfs::is_regular_file(file, error);
}

/// Gives the path when the file exists, else an empty path.
stdfs::path if_exists(stdfs::path file) {
    return is_file(file) ? std::move(file) : stdfs::path();
}

/// Gives a path with text added to the file name.
stdfs::path with_suffix(const stdfs::path& base, const char* suffix) {
    stdfs::path out = base;
    out += suffix;
    return out;
}

/// Removes a suffix from a file name. The case of the letters is not important.
/// Gives an empty path when the name does not end with the suffix, or has nothing before it.
stdfs::path without_suffix(const stdfs::path& file, std::string_view suffix) {
    const std::string name = path_to_utf8(file.filename());
    if (name.size() <= suffix.size()) {
        return {};
    }
    const auto same = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; };
    if (!std::equal(suffix.begin(), suffix.end(), name.end() - static_cast<std::ptrdiff_t>(suffix.size()),
                    [&same](char want, char have) { return same(have, want); })) {
        return {};
    }
    return file.parent_path() / path_from_utf8(std::string_view(name).substr(0, name.size() - suffix.size()));
}

/// Checks that the size of the picture is possible, so that damaged metadata does not cause a bad read.
Result<void> check_shape(const CaptureInfo& info, u32 field_lines) {
    if (info.width < 256 || info.width > 8192 || field_lines < 200 || field_lines > 700 ||
        info.active_start + 64 > info.active_end || info.active_end > info.width || info.burst_start > info.burst_end ||
        info.burst_end > info.width) {
        return fail(ErrorCode::parse, "The metadata has a picture size that is not possible");
    }
    return {};
}

/// The common part of both kinds of set: the sample files and the place of the lines in a frame.
class FieldCapture : public Capture {
protected:
    using Capture::Capture;

    /// Opens the video files.
    /// @param luma    The levels of the composite video or the luma.
    /// @param chroma  The levels of the chroma.
    Result<void> open_video(const LevelMap& luma, const LevelMap& chroma) {
        if (auto done = video_.open(files_.video, luma); !done) {
            return done;
        }
        return info_.separate_chroma ? chroma_.open(files_.chroma, chroma) : Result<void>();
    }

    /// Sets the sizes of a frame that is empty.
    void prepare(CompositeFrame& out) const {
        const usize size = usize{info_.width} * info_.lines;
        out.width = info_.width;
        out.rows = info_.lines;
        out.signal.assign(size, 0.0F);
        out.chroma.assign(info_.separate_chroma ? size : 0, 0.0F);
        out.row_offset.assign(info_.lines, 0.0F);
        out.row_phase.assign(info_.lines, 0.0);
        out.dropouts.clear();
        out.codes = {};
    }

    /// Gives the row in the picture of a line of a field.
    /// @param field  0 for the first field and 1 for the second field.
    /// @param line   The line in the field, from 0.
    [[nodiscard]] static u32 row_of(u32 field, u32 line) noexcept { return 2 * line + field; }

    SampleFile video_;
    SampleFile chroma_;
};

/// A .tbc file with its metadata.
class TbcCapture final : public FieldCapture {
public:
    /// Opens the set.
    static Result<std::unique_ptr<Capture>> open(CaptureFiles files) {
        const bool database = lower_extension(files.metadata) == ".db";
        auto read = database ? detail::read_tbc_database(files.metadata) : detail::read_tbc_json(files.metadata);
        if (!read) {
            return read.error();
        }
        detail::TbcMetadata data = std::move(read).value();
        data.info.separate_chroma = !files.chroma.empty();
        data.info.lines = 2 * data.field_lines;
        if (auto shape = check_shape(data.info, data.field_lines); !shape) {
            return shape.error();
        }
        if (!(data.white - data.black > 1.0)) {
            return fail(ErrorCode::parse, "The metadata has video levels that are not possible");
        }
        std::vector<SoundFormat> sound;
        if (!files.sound.empty()) {
            std::error_code error;
            const u64 size = stdfs::file_size(files.sound.front(), error);
            SoundFormat format = data.sound;
            // Some versions of the decoder write a rate of 0. The usual rate is then correct.
            format.rate = format.rate == 0 ? 44100 : format.rate;
            format.frames = error ? 0 : size / (u64{format.channels} * format.bits / 8);
            sound.push_back(format);
        }
        const LevelMap luma = LevelMap::between(data.black, data.white);
        LevelMap chroma = luma;
        chroma.bias = -32768.0 * chroma.scale;  // The chroma swings around the middle of the 16-bit range.
        std::unique_ptr<TbcCapture> out(new TbcCapture(std::move(data.info), std::move(files), std::move(sound)));
        out->field_lines_ = data.field_lines;
        out->fields_ = std::move(data.fields);
        out->dropouts_ = std::move(data.dropouts);
        if (auto done = out->open_video(luma, chroma); !done) {
            return done.error();
        }
        out->find_frames();
        return std::unique_ptr<Capture>(std::move(out));
    }

    /// See Capture::read().
    Result<void> read(u64 frame, CompositeFrame& out) override {
        if (frame >= info_.frames) {
            return fail(ErrorCode::invalid_argument, "The frame is after the end of the capture");
        }
        prepare(out);
        const usize field_samples = usize{info_.width} * field_lines_;
        const f64 cycles = traits_of(info_.system).cycles_per_line;
        field_.resize(field_samples);
        for (u32 half = 0; half < 2; ++half) {
            const u32 field = first_field(frame) + half;
            const auto copy = [&](SampleFile& file, std::vector<f32>& picture) -> Result<void> {
                if (auto done = file.read(u64{field} * field_samples, field_); !done) {
                    return done;
                }
                for (u32 line = 0; line < field_lines_; ++line) {
                    std::copy_n(field_.data() + usize{line} * info_.width, info_.width,
                                picture.data() + usize{row_of(half, line)} * info_.width);
                }
                return {};
            };
            if (auto done = copy(video_, out.signal); !done) {
                return done;
            }
            if (info_.separate_chroma) {
                if (auto done = copy(chroma_, out.chroma); !done) {
                    return done;
                }
            }
            for (u32 line = 0; line < field_lines_; ++line) {
                const f64 phase = line * cycles;
                out.row_phase[row_of(half, line)] = phase - std::floor(phase);
            }
            out.codes[half] = fields_[field].codes;
            add_dropouts(field, half, out);
        }
        return {};
    }

    /// See Capture::read_codes().
    Result<std::array<FieldCodes, 2>> read_codes(u64 frame) override {
        if (frame >= info_.frames) {
            return fail(ErrorCode::invalid_argument, "The frame is after the end of the capture");
        }
        const u32 field = first_field(frame);
        return std::array<FieldCodes, 2>{fields_[field].codes, fields_[field + 1].codes};
    }

    /// See Capture::sound_position().
    u64 sound_position(usize index, u64 frame) const noexcept override {
        if (sound_start_.back() == 0) {
            return Capture::sound_position(index, frame);
        }
        return std::min(field_position(sound_start_, frame), sound_[index].frames);
    }

    /// See Capture::digital_span().
    ByteSpan digital_span(u64 frame) const noexcept override {
        if (files_.digital.empty() || frame >= info_.frames) {
            return {};
        }
        const u64 from = field_position(digital_start_, frame);
        return {from, field_position(digital_start_, frame + 1) - from};
    }

private:
    using FieldCapture::FieldCapture;

    /// Finds the pairs of fields that make a frame, and adds the sizes of the sound and the digital track. A field
    /// that has no partner is not in a frame.
    void find_frames() {
        const u64 field_samples = u64{info_.width} * field_lines_;
        const auto stored = static_cast<usize>(std::min<u64>(video_.samples() / field_samples, fields_.size()));
        for (usize i = 0; i + 1 < stored;) {
            if (fields_[i].first && !fields_[i + 1].first) {
                frames_.push_back(static_cast<u32>(i));
                i += 2;
            } else {
                ++i;
            }
        }
        info_.frames = frames_.size();
        sound_start_.assign(1, 0);
        digital_start_.assign(1, 0);
        for (const detail::FieldRecord& field : fields_) {
            sound_start_.push_back(sound_start_.back() + field.sound_frames);
            digital_start_.push_back(digital_start_.back() + field.digital_bytes);
        }
    }

    /// Gives the first field of a frame. The frame must be in the capture.
    [[nodiscard]] u32 first_field(u64 frame) const noexcept { return frames_[static_cast<usize>(frame)]; }

    /// Gives the value of a list of field starts at the start of a frame. The frame after the last one gives the end.
    [[nodiscard]] u64 field_position(const std::vector<u64>& starts, u64 frame) const noexcept {
        return frame < frames_.size() ? starts[first_field(frame)] : starts.back();
    }

    /// Adds the dropouts of a field to a frame.
    void add_dropouts(u32 field, u32 half, CompositeFrame& out) const {
        auto it = std::lower_bound(dropouts_.begin(), dropouts_.end(), field,
                                   [](const detail::FieldDropout& drop, u32 want) { return drop.field < want; });
        for (; it != dropouts_.end() && it->field == field; ++it) {
            const u32 end = std::min(it->end, info_.width);
            if (it->line < field_lines_ && it->start < end) {
                out.dropouts.push_back({row_of(half, it->line), it->start, end});
            }
        }
    }

    u32 field_lines_{0};
    std::vector<detail::FieldRecord> fields_;
    std::vector<detail::FieldDropout> dropouts_;
    std::vector<u32> frames_;  // The first field of each frame.
    std::vector<u64> sound_start_;
    std::vector<u64> digital_start_;
    std::vector<f32> field_;
};

/// The shape and the 10-bit levels of a CVBS file of one system.
struct CvbsPreset {
    const char* name;
    VideoSystem system;
    u32 frame_samples;
    u32 width;
    u32 field_lines;  ///< The lines of the first field, which is the longer one.
    f64 blanking;
    f64 black;
    f64 white;
    u32 burst_start;
    u32 burst_end;
    u32 active_start;
    u32 active_end;
};

/// The presets of the CVBS file format. The burst and the picture have the positions of the line timing of each system.
constexpr CvbsPreset kPresets[] = {
    {"NTSC", VideoSystem::ntsc, 477750, 910, 263, 240, 282, 800, 74, 110, 134, 894},
    {"PAL_M", VideoSystem::pal_m, 477225, 909, 263, 240, 282, 800, 83, 115, 134, 894},
    {"PAL", VideoSystem::pal, 709379, 1135, 313, 256, 256, 844, 98, 138, 185, 1107},
    {"SECAM", VideoSystem::secam, 709379, 1135, 313, 256, 256, 844, 98, 138, 185, 1107},
};

/// Gives the 10-bit value of the stored numbers: value10 = stored * scale + bias.
/// It fails with unsupported for a raw capture, which has no fixed place for the lines.
Result<LevelMap> cvbs_encoding(std::string_view name, f64 blanking) {
    if (name == "CVBS_U10_4FSC") {
        return LevelMap{1.0, 0.0, true};
    }
    if (name == "CVBS_U16_4FSC") {
        return LevelMap{1.0 / 64.0, 0.0, false};
    }
    if (name == "CVBS_TPG21_4FSC") {
        return LevelMap{1.0 / 64.0, 508.0, true};
    }
    if (name == "CVBS_S16_4FSC") {
        return LevelMap{1.0 / 32.0, blanking, true};
    }
    return fail(ErrorCode::unsupported, "The capture is a raw signal (" + std::string(name) + "). Decode it first");
}

/// A set in the CVBS file format.
class CvbsCapture final : public FieldCapture {
public:
    /// Opens the set.
    static Result<std::unique_ptr<Capture>> open(CaptureFiles files) {
        auto opened = detail::open_metadata(files.metadata);
        if (!opened) {
            return opened.error();
        }
        auto rows = opened.value()->query(
            "SELECT preset, sample_encoding_preset, signal_type, decoder, black_level, capture_notes "
            "FROM cvbs_file ORDER BY cvbs_file_id LIMIT 1");
        if (!rows) {
            return rows.error();
        }
        if (rows.value().rows.empty()) {
            return fail(ErrorCode::parse, "The metadata has no capture");
        }
        const std::vector<db::Value>& row = rows.value().rows.front();
        const auto text = [&row](usize column) {
            const auto* value = std::get_if<std::string>(&row[column]);
            return value != nullptr ? *value : std::string();
        };
        const auto preset = std::find_if(std::begin(kPresets), std::end(kPresets),
                                         [&text](const CvbsPreset& one) { return text(0) == one.name; });
        if (preset == std::end(kPresets)) {
            return fail(ErrorCode::unsupported, "The capture has an unknown video system: " + text(0));
        }
        auto encoding = cvbs_encoding(text(1), preset->blanking);
        if (!encoding) {
            return encoding.error();
        }
        const LevelMap value10 = encoding.value();
        f64 black = preset->black;
        if (const auto* level = std::get_if<s64>(&row[4]); level != nullptr) {
            black = static_cast<f64>(*level) * value10.scale + value10.bias;
        }
        if (!(preset->white - black > 1.0)) {
            return fail(ErrorCode::parse, "The metadata has video levels that are not possible");
        }
        CaptureInfo info;
        info.system = preset->system;
        info.system_name = text(0);
        info.decoder = text(3);
        info.notes = text(5);
        info.separate_chroma = text(2) == "yc";
        if (info.separate_chroma == files.chroma.empty()) {
            return fail(ErrorCode::not_found, "The capture does not have the video files that its metadata names");
        }
        const SystemTraits& traits = traits_of(info.system);
        info.sample_rate = f64{1.0} * preset->frame_samples * traits.rate_num / traits.rate_den;
        info.width = preset->width;
        info.lines = 2 * preset->field_lines;
        info.active_start = preset->active_start;
        info.active_end = preset->active_end;
        info.burst_start = preset->burst_start;
        info.burst_end = preset->burst_end;
        std::vector<SoundFormat> sound;
        for (const stdfs::path& file : files.sound) {
            auto format = detail::read_wav_header(file);
            if (!format) {
                return format.error();
            }
            sound.push_back(format.value());
        }
        std::unique_ptr<CvbsCapture> out(new CvbsCapture(std::move(info), std::move(files), std::move(sound)));
        out->preset_ = &*preset;
        // Two maps in a row: from the stored number to 10 bits, and from 10 bits to the level.
        const f64 scale = 1.0 / (preset->white - black);
        const LevelMap luma{value10.scale * scale, (value10.bias - black) * scale, value10.is_signed};
        const LevelMap chroma{value10.scale * scale, (value10.bias - 512.0) * scale, value10.is_signed};
        if (auto done = out->open_video(luma, chroma); !done) {
            return done.error();
        }
        out->info_.frames = out->video_.samples() / preset->frame_samples;
        if (auto done = out->read_extensions(); !done) {
            return done.error();
        }
        return std::unique_ptr<Capture>(std::move(out));
    }

    /// See Capture::read().
    Result<void> read(u64 frame, CompositeFrame& out) override {
        if (frame >= info_.frames) {
            return fail(ErrorCode::invalid_argument, "The frame is after the end of the capture");
        }
        prepare(out);
        // The last line of a PAL frame can start before the end of the frame by less than a row. The extra samples come
        // from the next frame.
        samples_.resize(usize{preset_->frame_samples} + info_.width);
        const u64 first = frame * preset_->frame_samples;
        const auto copy = [&](SampleFile& file, std::vector<f32>& picture) -> Result<void> {
            if (auto done = file.read(first, samples_); !done) {
                return done;
            }
            for (u32 line = 0; line < frame_lines(); ++line) {
                std::copy_n(samples_.data() + line_start(line), info_.width,
                            picture.data() + usize{picture_row(line)} * info_.width);
            }
            return {};
        };
        if (auto done = copy(video_, out.signal); !done) {
            return done;
        }
        if (info_.separate_chroma) {
            if (auto done = copy(chroma_, out.chroma); !done) {
                return done;
            }
        }
        for (u32 line = 0; line < frame_lines(); ++line) {
            const u32 start = line_start(line);
            const u32 row = picture_row(line);
            const u64 exact = u64{line} * preset_->frame_samples;  // In parts of 1 / frame_lines of a sample.
            out.row_offset[row] =
                static_cast<f32>(static_cast<f64>(u64{start} * frame_lines() - exact) / frame_lines());
            out.row_phase[row] = (start % 4) * 0.25;
        }
        add_dropouts(frame, out);
        if (info_.tape_format.empty()) {
            for (u32 field = 0; field < 2; ++field) {
                for (u32 i = 0; i < 3; ++i) {
                    out.codes[field][i] =
                        read_biphase_code({out.row(row_of(field, kFirstCodeLine + i)), info_.width}, info_.sample_rate);
                }
            }
        }
        return {};
    }

    /// See Capture::read_codes().
    Result<std::array<FieldCodes, 2>> read_codes(u64 frame) override {
        if (frame >= info_.frames) {
            return fail(ErrorCode::invalid_argument, "The frame is after the end of the capture");
        }
        std::array<FieldCodes, 2> out{};
        samples_.resize(info_.width);
        for (u32 field = 0; field < 2; ++field) {
            for (u32 i = 0; i < 3; ++i) {
                const u32 line = field * preset_->field_lines + kFirstCodeLine + i;
                if (auto done = video_.read(frame * preset_->frame_samples + line_start(line), samples_); !done) {
                    return done.error();
                }
                out[field][i] = read_biphase_code(samples_, info_.sample_rate);
            }
        }
        return out;
    }

    /// See Capture::digital_span().
    ByteSpan digital_span(u64 frame) const noexcept override {
        return frame < digital_.size() ? digital_[static_cast<usize>(frame)] : ByteSpan{};
    }

private:
    /// The dropout of a frame. start is a sample of the frame.
    struct FrameDropout {
        u32 frame{0};
        u32 start{0};
        u32 count{0};
    };

    using FieldCapture::FieldCapture;

    /// Gives the lines of a frame: 525 or 625.
    [[nodiscard]] u32 frame_lines() const noexcept { return 2 * preset_->field_lines - 1; }

    /// Gives the first sample of a line in the frame: the first sample at or after the line start.
    [[nodiscard]] u32 line_start(u32 line) const noexcept {
        const u64 lines = frame_lines();
        return static_cast<u32>((u64{line} * preset_->frame_samples + lines - 1) / lines);
    }

    /// Gives the row in the picture of a line of the frame.
    [[nodiscard]] u32 picture_row(u32 line) const noexcept {
        const u32 first = preset_->field_lines;
        return line < first ? row_of(0, line) : row_of(1, line - first);
    }

    /// Reads the dropouts and the index of the digital track.
    Result<void> read_extensions() {
        if (!files_.dropouts.empty()) {
            auto rows = query(files_.dropouts,
                              "SELECT frame_id, sample_start, sample_count FROM dropout_run "
                              "ORDER BY frame_id, sample_start");
            if (!rows) {
                return rows.error();
            }
            for (const auto& row : rows.value()) {
                if (row[0] < info_.frames && row[1] < preset_->frame_samples) {
                    const u64 count = std::min<u64>(row[2], preset_->frame_samples - row[1]);
                    dropouts_.push_back({static_cast<u32>(row[0]), static_cast<u32>(row[1]), static_cast<u32>(count)});
                }
            }
        }
        if (!files_.digital_index.empty()) {
            auto rows = query(files_.digital_index, "SELECT frame_id, t_value_offset, t_value_count FROM efm_frame");
            if (!rows) {
                return rows.error();
            }
            digital_.resize(static_cast<usize>(info_.frames));
            for (const auto& row : rows.value()) {
                if (row[0] < digital_.size()) {
                    digital_[static_cast<usize>(row[0])] = {row[1], row[2]};
                }
            }
        }
        return {};
    }

    /// Reads all the rows of three whole numbers. A negative number becomes a very large one, so the checks of the
    /// caller reject it.
    static Result<std::vector<std::array<u64, 3>>> query(const stdfs::path& file, std::string_view sql) {
        auto opened = detail::open_metadata(file);
        if (!opened) {
            return opened.error();
        }
        auto statement = opened.value()->prepare(sql);
        if (!statement) {
            return statement.error();
        }
        std::vector<std::array<u64, 3>> out;
        for (;;) {
            auto more = statement.value()->step();
            if (!more) {
                return more.error();
            }
            if (!more.value()) {
                return out;
            }
            std::array<u64, 3> row{};
            for (int i = 0; i < 3; ++i) {
                row[static_cast<usize>(i)] = static_cast<u64>(statement.value()->column_int(i));
            }
            out.push_back(row);
        }
    }

    /// Adds the dropouts of a frame. A dropout that continues in the next line becomes one entry for each line.
    void add_dropouts(u64 frame, CompositeFrame& out) const {
        auto it = std::lower_bound(dropouts_.begin(), dropouts_.end(), frame,
                                   [](const FrameDropout& drop, u64 want) { return drop.frame < want; });
        for (; it != dropouts_.end() && it->frame == frame; ++it) {
            const u32 end = it->start + it->count;
            u32 line = static_cast<u32>(u64{it->start} * frame_lines() / preset_->frame_samples);
            for (; line < frame_lines() && line_start(line) < end; ++line) {
                const u32 start = line_start(line);
                const u32 from = it->start > start ? it->start - start : 0;
                const u32 to = std::min(end - start, info_.width);
                if (from < to) {
                    out.dropouts.push_back({picture_row(line), from, to});
                }
            }
        }
    }

    const CvbsPreset* preset_{nullptr};
    std::vector<FrameDropout> dropouts_;
    std::vector<ByteSpan> digital_;
    std::vector<f32> samples_;
};

/// Finds the files of a .tbc set.
CaptureFiles find_tbc_files(const stdfs::path& base) {
    CaptureFiles files;
    files.video = with_suffix(base, ".tbc");
    files.chroma = if_exists(with_suffix(base, "_chroma.tbc"));
    files.metadata = if_exists(with_suffix(base, ".tbc.db"));
    if (files.metadata.empty()) {
        files.metadata = with_suffix(base, ".tbc.json");
    }
    if (const auto sound = with_suffix(base, ".pcm"); is_file(sound)) {
        files.sound.push_back(sound);
    }
    files.digital = if_exists(with_suffix(base, ".efm"));
    return files;
}

/// Finds the files of a set in the CVBS file format.
CaptureFiles find_cvbs_files(const stdfs::path& base) {
    CaptureFiles files;
    files.video = with_suffix(base, ".cvbs");
    if (!is_file(files.video) && is_file(with_suffix(base, ".cvbsy"))) {
        files.video = with_suffix(base, ".cvbsy");
        files.chroma = if_exists(with_suffix(base, ".cvbsc"));
    }
    files.metadata = with_suffix(base, ".meta");
    files.dropouts = if_exists(with_suffix(base, ".dropouts.meta"));
    for (int i = 0; i < 8; ++i) {
        const auto sound = with_suffix(base, ("_audio_" + std::to_string(i) + ".wav").c_str());
        if (is_file(sound)) {
            files.sound.push_back(sound);
        }
    }
    files.digital = if_exists(with_suffix(base, ".efm"));
    files.digital_index = if_exists(with_suffix(base, ".efm.meta"));
    return files;
}

/// The name endings of the files of a set.
constexpr const char* kTbcSuffixes[] = {".tbc.db", ".tbc.json", ".tbc"};
constexpr const char* kCvbsSuffixes[] = {".cvbs", ".cvbsy", ".cvbsc"};

}  // namespace

/// Gives the text for each value of the enumeration.
const char* to_string(VideoSystem system) noexcept {
    switch (system) {
        case VideoSystem::ntsc: return "NTSC";
        case VideoSystem::pal: return "PAL";
        case VideoSystem::pal_m: return "PAL-M";
        case VideoSystem::secam: return "SECAM";
        case VideoSystem::other: break;
    }
    return "Other";
}

/// Compares the name without its case and without the separators.
VideoSystem parse_video_system(std::string_view name) noexcept {
    std::string key;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            key += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    if (key == "NTSC" || key == "NTSCJ") {
        return VideoSystem::ntsc;
    }
    if (key == "PAL") {
        return VideoSystem::pal;
    }
    if (key == "PALM" || key == "MPAL") {
        return VideoSystem::pal_m;
    }
    return key == "SECAM" || key == "MESECAM" ? VideoSystem::secam : VideoSystem::other;
}

/// Gives an entry of the fixed table.
const SystemTraits& traits_of(VideoSystem system) noexcept {
    // The PAL pixel is 0.8317 wide: 702 pixels of 13.5 MHz with the shape 128:117 have the same width as 922.4 samples.
    static constexpr SystemTraits kNtsc{525, 30000, 1001, 227.5, 20.0 / 92.5, 6.0 / 7.0, 43, 480, false};
    static constexpr SystemTraits kPal{625, 25, 1, 283.7516, 0.15 / 0.7, 0.8317, 44, 576, true};
    static constexpr SystemTraits kPalM{525, 30000, 1001, 227.25, 20.0 / 92.5, 6.0 / 7.0, 43, 480, true};
    switch (system) {
        case VideoSystem::ntsc: return kNtsc;
        case VideoSystem::pal_m: return kPalM;
        default: return kPal;
    }
}

/// Calculates the position from the two rates with whole numbers, so it does not drift.
u64 Capture::sound_position(usize index, u64 frame) const noexcept {
    const SystemTraits& traits = traits_of(info_.system);
    const SoundFormat& format = sound_[index];
    const u64 position = (frame * format.rate * traits.rate_den + traits.rate_num / 2) / traits.rate_num;
    return std::min(position, format.frames);
}

/// Compares the end of the name with the names that the decoders use.
bool is_capture_file(const stdfs::path& file) {
    const auto ends = [&file](const char* suffix) { return !without_suffix(file, suffix).empty(); };
    return std::any_of(std::begin(kTbcSuffixes), std::end(kTbcSuffixes), ends) ||
           std::any_of(std::begin(kCvbsSuffixes), std::end(kCvbsSuffixes), ends);
}

/// Finds the kind of set from the name, then opens it with the reader of that kind.
Result<std::unique_ptr<Capture>> open_capture(const stdfs::path& file) {
    CaptureFiles files;
    bool cvbs = false;
    // The chroma file of a tape has the same ending as the luma file.
    if (const auto base = without_suffix(file, "_chroma.tbc"); !base.empty() && is_file(with_suffix(base, ".tbc"))) {
        files = find_tbc_files(base);
    }
    for (const char* suffix : kTbcSuffixes) {
        if (const auto base = without_suffix(file, suffix); files.video.empty() && !base.empty()) {
            files = find_tbc_files(base);
        }
    }
    for (const char* suffix : {kCvbsSuffixes[0], kCvbsSuffixes[1], kCvbsSuffixes[2], ".meta"}) {
        if (const auto base = without_suffix(file, suffix); files.video.empty() && !base.empty()) {
            files = find_cvbs_files(base);
            cvbs = true;
        }
    }
    if (files.video.empty()) {
        return fail(ErrorCode::unsupported, "The file is not a decoded LaserDisc or tape capture");
    }
    if (!is_file(files.video)) {
        return fail(ErrorCode::not_found, "The capture has no video file: " + path_to_utf8(files.video.filename()));
    }
    if (!is_file(files.metadata)) {
        return fail(ErrorCode::not_found,
                    "The capture has no metadata file: " + path_to_utf8(files.metadata.filename()));
    }
    return cvbs ? CvbsCapture::open(std::move(files)) : TbcCapture::open(std::move(files));
}

}  // namespace dc::analog

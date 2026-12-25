// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/cancel.hpp>
#include <deckcast/disc_jobs/cue_plan.hpp>

#include "cue_audio.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <span>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// The state of an audio stream: the segment, the position in it, and the open file.
class StreamState {
public:
    /// Makes the state of a plan.
    StreamState(std::vector<BurnSegment> segments, const std::atomic<bool>* cancel)
        : segments_(std::move(segments)), cancel_(cancel) {}

    /// Fills the bytes with the next audio of the stream. After the last segment it gives silence.
    Result<void> fill(std::span<u8> out) {
        if (out.size() % static_cast<usize>(kFrameBytes) != 0) {
            return fail(ErrorCode::invalid_argument, "The writer asked for part of a sample");
        }
        if (is_cancelled(cancel_)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        while (!out.empty()) {
            if (segment_ >= segments_.size()) {
                std::fill(out.begin(), out.end(), u8{0});
                return {};
            }
            const auto& segment = segments_[segment_];
            const s64 left = segment.frames - position_;
            const auto take =
                static_cast<usize>(std::min<s64>(left, static_cast<s64>(out.size() / static_cast<usize>(kFrameBytes))));
            auto part = out.first(take * static_cast<usize>(kFrameBytes));
            Result<void> done = segment.file.empty() ? silence(part) : read(segment, part);
            if (!done.ok()) {
                return done;
            }
            position_ += static_cast<s64>(take);
            out = out.subspan(part.size());
            if (position_ == segment.frames) {
                ++segment_;
                position_ = 0;
            }
        }
        return {};
    }

private:
    /// Writes silence.
    static Result<void> silence(std::span<u8> out) {
        std::fill(out.begin(), out.end(), u8{0});
        return {};
    }

    /// Reads the next frames of a file segment.
    Result<void> read(const BurnSegment& segment, std::span<u8> out) {
        const s64 at = segment.first + position_;
        if (segment.kind != BurnFileKind::decoded) {
            return read_raw(segment, at, out);
        }
        if (decoder_ == nullptr || open_file_ != segment.file || decoder_->position() != at) {
            if (decoder_ == nullptr || open_file_ != segment.file) {
                auto opened = open_decoder(segment.file);
                if (!opened.ok()) {
                    return opened.error();
                }
                decoder_ = std::move(opened.value());
                open_file_ = segment.file;
            }
            if (decoder_->position() != at) {
                if (auto moved = decoder_->seek(at); !moved.ok()) {
                    return moved;
                }
            }
        }
        const usize frames = out.size() / static_cast<usize>(kFrameBytes);
        buffer_.resize(frames * 2);
        usize got = 0;
        while (got < frames) {
            auto read = decoder_->read(std::span<f32>(buffer_).subspan(got * 2));
            if (!read.ok()) {
                return read.error();
            }
            if (read.value() == 0) {
                return fail(ErrorCode::io,
                            segment.file.filename().string() + " is shorter than when the burn checked it");
            }
            got += read.value();
        }
        for (usize i = 0; i < frames * 2; ++i) {
            const f32 scaled = std::nearbyint(buffer_[i] * 32768.0F);
            const auto sample = static_cast<s16>(std::clamp(scaled, -32768.0F, 32767.0F));
            const auto bits = static_cast<u16>(sample);
            out[2 * i] = static_cast<u8>(bits & 0xFFU);
            out[2 * i + 1] = static_cast<u8>(bits >> 8U);
        }
        return {};
    }

    /// Reads raw samples at a frame of a BIN file, and swaps the bytes of a big-endian file.
    Result<void> read_raw(const BurnSegment& segment, s64 at, std::span<u8> out) {
        if (!raw_.is_open() || open_file_ != segment.file) {
            decoder_.reset();
            raw_.close();
            raw_.clear();
            raw_.open(segment.file, std::ios::binary);
            if (!raw_) {
                return fail(ErrorCode::io, "Cannot open " + segment.file.string());
            }
            open_file_ = segment.file;
        }
        if (segment.kind == BurnFileKind::raw_cdg) {
            return read_cdg_audio(segment, at, out);
        }
        raw_.seekg(static_cast<std::streamoff>(at * kFrameBytes));
        raw_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (raw_.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when the burn checked it");
        }
        if (segment.kind == BurnFileKind::raw_big_endian) {
            for (usize i = 0; i + 1 < out.size(); i += 2) {
                std::swap(out[i], out[i + 1]);
            }
        }
        return {};
    }

    /// Reads the audio of a CDG file from frame at: the audio part of each 2448-byte sector.
    Result<void> read_cdg_audio(const BurnSegment& segment, s64 at, std::span<u8> out) {
        while (!out.empty()) {
            const s64 sector = at / kSectorFrames;
            const s64 within = at % kSectorFrames;
            const auto take =
                static_cast<usize>(std::min<s64>((kSectorFrames - within) * kFrameBytes, static_cast<s64>(out.size())));
            raw_.seekg(static_cast<std::streamoff>(sector * kCdgSectorBytes + within * kFrameBytes));
            raw_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(take));
            if (raw_.gcount() != static_cast<std::streamsize>(take)) {
                return fail(ErrorCode::io,
                            segment.file.filename().string() + " is shorter than when the burn checked it");
            }
            out = out.subspan(take);
            at += static_cast<s64>(take) / kFrameBytes;
        }
        return {};
    }

    std::vector<BurnSegment> segments_;
    const std::atomic<bool>* cancel_;
    usize segment_{0};
    s64 position_{0};
    std::filesystem::path open_file_;
    std::unique_ptr<media::Decoder> decoder_;
    std::ifstream raw_;
    std::vector<f32> buffer_;
};

/// The state of the R-W sub-channel stream of a plan: the segment and the frame in it.
class SubcodeState {
public:
    /// Makes the state of a plan.
    SubcodeState(std::vector<BurnSegment> segments, const std::atomic<bool>* cancel)
        : segments_(std::move(segments)), cancel_(cancel) {}

    /// Fills the bytes with the R-W data of the next sectors: 96 bytes for each sector.
    Result<void> fill(std::span<u8> out) {
        if (out.size() % kSubcodeBytes != 0) {
            return fail(ErrorCode::invalid_argument, "The writer asked for part of the sub-channel of a sector");
        }
        if (is_cancelled(cancel_)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        for (usize at = 0; at < out.size(); at += kSubcodeBytes) {
            auto part = out.subspan(at, kSubcodeBytes);
            std::fill(part.begin(), part.end(), u8{0});
            while (segment_ < segments_.size() && position_ >= segments_[segment_].frames) {
                position_ -= segments_[segment_].frames;
                ++segment_;
            }
            if (segment_ < segments_.size() && segments_[segment_].kind == BurnFileKind::raw_cdg) {
                if (auto read = read_sector(segments_[segment_], part); !read.ok()) {
                    return read;
                }
            } else if (segment_ < segments_.size() && !segments_[segment_].cdg.empty()) {
                read_cdg_file(segments_[segment_], part);
            }
            position_ += kSectorFrames;
        }
        return {};
    }

private:
    /// Reads the R-W data of the sector at the position in a CDG file segment.
    Result<void> read_sector(const BurnSegment& segment, std::span<u8> out) {
        if (!file_.is_open() || open_file_ != segment.file) {
            file_.close();
            file_.clear();
            file_.open(segment.file, std::ios::binary);
            if (!file_) {
                return fail(ErrorCode::io, "Cannot open " + segment.file.string());
            }
            open_file_ = segment.file;
        }
        const s64 sector = (segment.first + position_) / kSectorFrames;
        file_.seekg(static_cast<std::streamoff>(sector * kCdgSectorBytes + kAudioSectorBytes));
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (file_.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, segment.file.filename().string() + " is shorter than when the burn checked it");
        }
        return {};
    }

    /// Reads the R-W data of the sector at the position from the .cdg file of an audio file. A
    /// sector after the end of the .cdg file keeps zero R-W data.
    void read_cdg_file(const BurnSegment& segment, std::span<u8> out) {
        if (!file_.is_open() || open_file_ != segment.cdg) {
            file_.close();
            file_.clear();
            file_.open(segment.cdg, std::ios::binary);
            open_file_ = segment.cdg;
        }
        if (!file_) {
            file_.clear();
            if (!file_.is_open()) {
                return;
            }
        }
        const s64 sector = (segment.first + position_) / kSectorFrames;
        file_.seekg(static_cast<std::streamoff>(sector * static_cast<s64>(kSubcodeBytes)));
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (file_.gcount() != static_cast<std::streamsize>(out.size())) {
            std::fill(out.begin(), out.end(), u8{0});
            file_.clear();
        }
    }

    std::vector<BurnSegment> segments_;
    const std::atomic<bool>* cancel_;
    usize segment_{0};
    s64 position_{0};  ///< The frame in the segment.
    std::filesystem::path open_file_;
    std::ifstream file_;
};

}  // namespace

/// Gives the audio stream of a plan as a source for the writer.
cd::BurnSource burn_stream(const CueBurnPlan& plan, const std::atomic<bool>* cancel) {
    auto state = std::make_shared<StreamState>(plan.segments, cancel);
    return [state](std::span<u8> out) { return state->fill(out); };
}

/// Gives the R-W sub-channel of a plan as a source for the writer.
cd::BurnSource burn_subcode(const CueBurnPlan& plan, const std::atomic<bool>* cancel) {
    auto state = std::make_shared<SubcodeState>(plan.segments, cancel);
    return [state](std::span<u8> out) { return state->fill(out); };
}

}  // namespace dc::disc_jobs

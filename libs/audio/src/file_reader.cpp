// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/file_reader.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/media/decoder.hpp>

#include <cmath>
#include <utility>

namespace dc::audio {

namespace {

/// A FrameReader that reads a file with a dc_media Decoder.
class FileReader final : public FrameReader {
public:
    /// Takes an open decoder.
    explicit FileReader(std::unique_ptr<media::Decoder> decoder) noexcept : decoder_(std::move(decoder)) {}

    /// Gives the output sample rate of the decoder.
    [[nodiscard]] u32 sample_rate() const noexcept override { return decoder_->sample_rate(); }

    /// Gives the output channel count of the decoder.
    [[nodiscard]] u16 channels() const noexcept override { return decoder_->channels(); }

    /// Gives the length from the duration of the file, when the file gives it.
    [[nodiscard]] std::optional<s64> length() const noexcept override {
        const auto& duration = decoder_->info().duration_s;
        if (!duration) {
            return std::nullopt;
        }
        return static_cast<s64>(std::llround(*duration * decoder_->sample_rate()));
    }

    /// Decodes the next frames.
    [[nodiscard]] Result<usize> read(std::span<f32> interleaved) override { return decoder_->read(interleaved); }

    /// Moves the decoder to a frame.
    [[nodiscard]] Result<void> seek(s64 frame) override { return decoder_->seek(frame); }

private:
    std::unique_ptr<media::Decoder> decoder_;
};

}  // namespace

/// Opens an audio file as a FrameReader.
Result<std::unique_ptr<FrameReader>> open_file_reader(const std::filesystem::path& file, u32 sample_rate,
                                                      u16 channels) {
    auto decoder = media::Decoder::open(file, media::DecoderOptions{sample_rate, channels});
    if (!decoder) {
        return decoder.error();
    }
    return std::unique_ptr<FrameReader>(std::make_unique<FileReader>(std::move(decoder).value()));
}

/// Opens the bytes of an audio file in memory as a FrameReader.
Result<std::unique_ptr<FrameReader>> open_memory_reader(SharedBytes bytes, std::string_view name, u32 sample_rate,
                                                        u16 channels) {
    auto decoder = media::Decoder::open_memory(std::move(bytes), name, media::DecoderOptions{sample_rate, channels});
    if (!decoder) {
        return decoder.error();
    }
    return std::unique_ptr<FrameReader>(std::make_unique<FileReader>(std::move(decoder).value()));
}

/// Reads a whole audio file into memory, then opens it as a FrameReader.
Result<std::unique_ptr<FrameReader>> open_file_reader_in_memory(const std::filesystem::path& file, u32 sample_rate,
                                                                u16 channels, const ReadFileOptions& options) {
    auto bytes = read_file_bytes(file, options);
    if (!bytes) {
        return bytes.error();
    }
    return open_memory_reader(std::move(bytes).value(), path_to_utf8(file.filename()), sample_rate, channels);
}

}  // namespace dc::audio

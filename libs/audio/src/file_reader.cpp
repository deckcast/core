// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/file_reader.hpp>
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
    [[nodiscard]] std::uint32_t sample_rate() const noexcept override { return decoder_->sample_rate(); }

    /// Gives the output channel count of the decoder.
    [[nodiscard]] std::uint16_t channels() const noexcept override { return decoder_->channels(); }

    /// Gives the length from the duration of the file, when the file gives it.
    [[nodiscard]] std::optional<std::int64_t> length() const noexcept override {
        const auto& duration = decoder_->info().duration_s;
        if (!duration) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(std::llround(*duration * decoder_->sample_rate()));
    }

    /// Decodes the next frames.
    [[nodiscard]] Result<std::size_t> read(std::span<float> interleaved) override {
        return decoder_->read(interleaved);
    }

    /// Moves the decoder to a frame.
    [[nodiscard]] Result<void> seek(std::int64_t frame) override { return decoder_->seek(frame); }

private:
    std::unique_ptr<media::Decoder> decoder_;
};

}  // namespace

/// Opens an audio file as a FrameReader.
Result<std::unique_ptr<FrameReader>> open_file_reader(const std::filesystem::path& file, std::uint32_t sample_rate,
                                                      std::uint16_t channels) {
    auto decoder = media::Decoder::open(file, media::DecoderOptions{sample_rate, channels});
    if (!decoder) {
        return decoder.error();
    }
    return std::unique_ptr<FrameReader>(std::make_unique<FileReader>(std::move(decoder).value()));
}

}  // namespace dc::audio

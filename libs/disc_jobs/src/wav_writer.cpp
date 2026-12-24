// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/wav_writer.hpp>

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>

#include <cstring>
#include <limits>
#include <system_error>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// The sample frame of CD audio: 2 channels of 2 bytes.
constexpr u32 kFrameBytes = 4;

/// Gives the name of the part file.
std::filesystem::path part_path(const std::filesystem::path& file) {
    auto part = file;
    part += ".part";
    return part;
}

/// Opens a file for binary writing, with a UTF-8 path on all systems.
std::FILE* open_for_write(const std::filesystem::path& file) {
#ifdef _WIN32
    std::FILE* handle = nullptr;
    return _wfopen_s(&handle, file.c_str(), L"wb") == 0 ? handle : nullptr;
#else
    return std::fopen(file.c_str(), "wb");
#endif
}

}  // namespace

/// Fills the RIFF chunk, the fmt chunk of PCM and the header of the data chunk.
std::array<u8, 44> pcm_wav_header(u32 data_bytes, u32 rate, u16 channels, u16 bits) noexcept {
    using endian::put_le16;
    using endian::put_le32;
    const u32 block = u32{channels} * (u32{bits} / 8U);
    std::array<u8, 44> h{};
    std::memcpy(h.data(), "RIFF", 4);
    put_le32(h.data() + 4, 36U + data_bytes);
    std::memcpy(h.data() + 8, "WAVEfmt ", 8);
    put_le32(h.data() + 16, 16);  // The size of the fmt chunk.
    put_le16(h.data() + 20, 1);   // PCM.
    put_le16(h.data() + 22, channels);
    put_le32(h.data() + 24, rate);
    put_le32(h.data() + 28, rate * block);  // Bytes per second.
    put_le16(h.data() + 32, block);         // Block align.
    put_le16(h.data() + 34, bits);
    std::memcpy(h.data() + 36, "data", 4);
    put_le32(h.data() + 40, data_bytes);
    return h;
}

/// Uses 44100 Hz, 2 channels and 16 bits.
std::array<u8, 44> cd_wav_header(u32 data_bytes) noexcept {
    return pcm_wav_header(data_bytes, 44100, 2, 16);
}

/// Makes the folders, opens the part file and writes a header with a data size of 0.
Result<WavWriter> WavWriter::create(const std::filesystem::path& file) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot make the folder " + file.parent_path().string() + ": " + ec.message());
        }
    }
    std::FILE* handle = open_for_write(part_path(file));
    if (handle == nullptr) {
        return fail(ErrorCode::io, "Cannot make the file " + part_path(file).string());
    }
    // A large buffer: the rip gives blocks of about 37 kB.
    std::setvbuf(handle, nullptr, _IOFBF, usize{1} << 20U);
    WavWriter writer(file, handle);
    const auto header = cd_wav_header(0);
    if (std::fwrite(header.data(), 1, header.size(), handle) != header.size()) {
        return fail(ErrorCode::io, "Cannot write the file " + part_path(file).string());
    }
    return writer;
}

/// Removes the part file when the writer was not finished.
WavWriter::~WavWriter() {
    abandon();
}

/// Takes the file of the other writer.
WavWriter::WavWriter(WavWriter&& other) noexcept
    : file_(std::move(other.file_)), handle_(std::exchange(other.handle_, nullptr)), bytes_(other.bytes_) {}

/// Abandons this file and takes the file of the other writer.
WavWriter& WavWriter::operator=(WavWriter&& other) noexcept {
    if (this != &other) {
        this->abandon();
        file_ = std::move(other.file_);
        handle_ = std::exchange(other.handle_, nullptr);
        bytes_ = other.bytes_;
    }
    return *this;
}

/// Writes the bytes after the header.
Result<void> WavWriter::write(std::span<const u8> audio) {
    if (handle_ == nullptr) {
        return fail(ErrorCode::invalid_argument, "The WAV file is closed");
    }
    if (bytes_ + audio.size() > std::numeric_limits<u32>::max() - 36U) {
        return fail(ErrorCode::invalid_argument, "A WAV file cannot be larger than 4 GiB");
    }
    if (!audio.empty() && std::fwrite(audio.data(), 1, audio.size(), handle_) != audio.size()) {
        return fail(ErrorCode::io, "Cannot write the file " + part_path(file_).string());
    }
    bytes_ += audio.size();
    return {};
}

/// Writes the header again with the sizes, and renames the part file.
Result<void> WavWriter::finish() {
    if (handle_ == nullptr) {
        return fail(ErrorCode::invalid_argument, "The WAV file is closed");
    }
    if (bytes_ % kFrameBytes != 0) {
        return fail(ErrorCode::invalid_argument, "The audio does not end at a whole sample frame");
    }
    const auto header = cd_wav_header(static_cast<u32>(bytes_));
    const bool written =
        std::fseek(handle_, 0, SEEK_SET) == 0 && std::fwrite(header.data(), 1, header.size(), handle_) == header.size();
    const bool closed = std::fclose(std::exchange(handle_, nullptr)) == 0;
    const auto part = part_path(file_);
    if (!written || !closed) {
        std::error_code ignored;
        std::filesystem::remove(part, ignored);
        return fail(ErrorCode::io, "Cannot write the file " + part.string());
    }
    std::error_code ec;
    std::filesystem::rename(part, file_, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return fail(ErrorCode::io, "Cannot rename the file to " + file_.string());
    }
    return {};
}

/// Closes and removes the part file, when it is open.
void WavWriter::abandon() noexcept {
    if (handle_ != nullptr) {
        std::fclose(std::exchange(handle_, nullptr));
        std::error_code ignored;
        std::filesystem::remove(part_path(file_), ignored);
    }
}

}  // namespace dc::disc_jobs

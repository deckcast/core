// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "rip_files.hpp"

#include <algorithm>
#include <array>
#include <fstream>

namespace dc::disc_jobs {

namespace {

/// The bytes before the audio in a WAV file of the rip.
constexpr s64 kWavHeader = 44;

}  // namespace

/// Makes the WAV file of the result.
Result<void> FileState::open() {
    if (writer) {
        return {};
    }
    auto made = WavWriter::create(result.wav);
    if (!made.ok()) {
        return made.error();
    }
    writer.emplace(std::move(made).value());
    return {};
}

/// Opens the file, updates the checksums and writes the bytes.
Result<void> FileState::append(std::span<const u8> data) {
    if (auto ok = open(); !ok.ok()) {
        return ok;
    }
    crc.update(data);
    crc_skip_zero.update(data);
    hdcd.add(data);
    return writer->write(data);
}

/// Completes the WAV file and copies the checksums into the result.
Result<void> FileState::finish() {
    if (finished) {
        return {};
    }
    if (auto ok = open(); !ok.ok()) {
        return ok;
    }
    if (auto ok = writer->finish(); !ok.ok()) {
        return ok;
    }
    writer.reset();
    result.file_crc32 = crc.value();
    result.file_crc32_skip_zero = crc_skip_zero.value();
    keep_hdcd();
    finished = true;
    return {};
}

/// Copies the report, or removes the report of an earlier scan.
void FileState::keep_hdcd() {
    const auto report = hdcd.report();
    result.hdcd = report.detected ? std::optional(report) : std::nullopt;
}

/// Cuts the bytes at the borders of the files, and gives each part to its file.
Result<void> AudioRouter::write(std::span<const u8> data) {
    while (!data.empty()) {
        FileState* target = nullptr;
        s64 limit = position_ + static_cast<s64>(data.size());
        for (auto& f : files_) {
            if (position_ >= f.first_byte() && position_ < f.end_byte()) {
                target = &f;
                limit = std::min(limit, f.end_byte());
                break;
            }
            if (f.first_byte() > position_) {
                limit = std::min(limit, f.first_byte());
            }
        }
        const auto count = static_cast<usize>(limit - position_);
        const auto part = data.first(count);
        if (target != nullptr) {
            if (auto ok = target->append(part); !ok.ok()) {
                return ok;
            }
            if (limit == target->end_byte()) {
                if (auto ok = target->finish(); !ok.ok()) {
                    return ok;
                }
            }
        } else if (keep_dropped_) {
            drop(part);
        }
        position_ = limit;
        data = data.subspan(count);
    }
    return {};
}

/// Extends the last part, or starts a new part.
void AudioRouter::drop(std::span<const u8> part) {
    if (dropped_.empty() || dropped_.back().first + std::ssize(dropped_.back().second) != position_) {
        dropped_.emplace_back(position_, std::vector<u8>{});
    }
    auto& bytes = dropped_.back().second;
    bytes.insert(bytes.end(), part.begin(), part.end());
}

/// Fills the bytes from each file and each kept part that has a part of the range.
Result<void> DiscAudio::read(s64 position, std::span<u8> out) {
    std::fill(out.begin(), out.end(), u8{0});
    const s64 end = position + static_cast<s64>(out.size());
    for (const auto& f : files_) {
        const s64 a = std::max(f.first_byte(), position);
        const s64 b = std::min(f.end_byte(), end);
        if (a >= b) {
            continue;
        }
        std::ifstream in(f.result.wav, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(kWavHeader + a - f.first_byte()));
        in.read(reinterpret_cast<char*>(out.data() + (a - position)), static_cast<std::streamsize>(b - a));
        if (!in) {
            return fail(ErrorCode::io, "Cannot read the file " + f.result.wav.string());
        }
    }
    for (const auto& [first, data] : dropped_) {
        const s64 a = std::max(first, position);
        const s64 b = std::min(first + static_cast<s64>(data.size()), end);
        if (a < b) {
            const auto part =
                std::span<const u8>(data).subspan(static_cast<usize>(a - first), static_cast<usize>(b - a));
            std::copy(part.begin(), part.end(), out.data() + (a - position));
        }
    }
    return {};
}

/// Changes the word in its file, or in the kept audio.
Result<void> DiscAudio::add_word(s64 position, u16 value) {
    const auto change = [value](auto* word) {
        using Byte = std::remove_pointer_t<decltype(word)>;
        word[0] = static_cast<Byte>(static_cast<u8>(word[0]) ^ (value & 0xFFU));
        word[1] = static_cast<Byte>(static_cast<u8>(word[1]) ^ (value >> 8U));
    };
    for (const auto& f : files_) {
        if (position < f.first_byte() || position + 2 > f.end_byte()) {
            continue;
        }
        std::fstream io(f.result.wav, std::ios::binary | std::ios::in | std::ios::out);
        const auto at = static_cast<std::streamoff>(kWavHeader + position - f.first_byte());
        std::array<char, 2> word{};
        io.seekg(at);
        io.read(word.data(), 2);
        change(word.data());
        io.seekp(at);
        io.write(word.data(), 2);
        if (!io) {
            return fail(ErrorCode::io, "Cannot repair the file " + f.result.wav.string());
        }
        return {};
    }
    for (auto& [first, data] : dropped_) {
        if (position >= first && position + 2 <= first + static_cast<s64>(data.size())) {
            change(data.data() + (position - first));
        }
    }
    return {};
}

}  // namespace dc::disc_jobs

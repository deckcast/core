// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "sample_file.hpp"

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <system_error>

namespace dc::analog::detail {

/// Opens the file and keeps its size and its levels.
Result<void> SampleFile::open(const std::filesystem::path& file, const LevelMap& levels) {
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    file_.open(file, std::ios::binary);
    if (error || !file_) {
        return fail(ErrorCode::not_found, "Cannot open the video file " + path_to_utf8(file.filename()));
    }
    samples_ = size / 2;
    levels_ = levels;
    return {};
}

/// Reads the bytes and changes them to levels.
Result<void> SampleFile::read(u64 first, std::span<f32> out) {
    const u64 available = first < samples_ ? samples_ - first : 0;
    const auto count = static_cast<usize>(std::min<u64>(available, out.size()));
    bytes_.resize(count * 2);
    if (count > 0) {
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(first * 2));
        file_.read(reinterpret_cast<char*>(bytes_.data()), static_cast<std::streamsize>(bytes_.size()));
        if (!file_) {
            return fail(ErrorCode::io, "Cannot read the video file");
        }
    }
    const auto scale = static_cast<f32>(levels_.scale);
    const auto bias = static_cast<f32>(levels_.bias);
    const u8* in = bytes_.data();
    if (levels_.is_signed) {
        for (usize i = 0; i < count; ++i) {
            out[i] = static_cast<f32>(static_cast<s16>(endian::le16(in + 2 * i))) * scale + bias;
        }
    } else {
        for (usize i = 0; i < count; ++i) {
            out[i] = static_cast<f32>(endian::le16(in + 2 * i)) * scale + bias;
        }
    }
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(count), out.end(), 0.0F);
    return {};
}

/// Reads the chunks up to the samples, also of an RF64 file.
Result<SoundFormat> read_wav_header(const std::filesystem::path& file) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    std::ifstream in(file, std::ios::binary);
    if (error || !in) {
        return fail(ErrorCode::not_found, "Cannot open the sound file " + path_to_utf8(file.filename()));
    }
    const auto read = [&in](u64 at, std::span<u8> out) {
        in.clear();
        in.seekg(static_cast<std::streamoff>(at));
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        return static_cast<bool>(in);
    };
    std::array<u8, 40> head{};
    const auto is = [&head](const char* id) { return std::memcmp(head.data(), id, 4) == 0; };
    if (!read(0, std::span(head).first(12)) || (!is("RIFF") && !is("RF64")) ||
        std::memcmp(head.data() + 8, "WAVE", 4) != 0) {
        return fail(ErrorCode::parse, "The sound file is not a WAV file");
    }
    SoundFormat out;
    bool known = false;
    u64 long_size = 0;  // The size of the samples in the ds64 chunk of an RF64 file.
    for (u64 at = 12; at + 8 <= size;) {
        if (!read(at, std::span(head).first(8))) {
            break;
        }
        const u64 length = endian::le32(head.data() + 4);
        const u64 body = at + 8;
        if (is("data")) {
            const u64 frame_bytes = u64{out.channels} * (out.bits / 8U);
            if (!known || frame_bytes == 0) {
                break;
            }
            const u64 bytes = length == 0xFFFFFFFFU ? long_size : length;
            out.data_offset = body;
            // A decoder that stopped early can leave a size that is not correct.
            out.frames = (bytes == 0 ? size - body : std::min(bytes, size - body)) / frame_bytes;
            return out;
        }
        if (is("ds64") && length >= 16 && read(body, std::span(head).first(16))) {
            long_size = endian::le64(head.data() + 8);
        } else if (is("fmt ") && length >= 16) {
            const auto want = static_cast<usize>(std::min<u64>(length, head.size()));
            if (!read(body, std::span(head).first(want))) {
                break;
            }
            u32 tag = endian::le16(head.data());
            if (tag == 0xFFFEU && want >= 26) {
                tag = endian::le16(head.data() + 24);
            }
            out.channels = endian::le16(head.data() + 2);
            out.rate = endian::le32(head.data() + 4);
            out.bits = endian::le16(head.data() + 14);
            if (tag != 1 || (out.bits != 16 && out.bits != 24) || out.channels == 0 || out.rate == 0) {
                return fail(ErrorCode::unsupported, "The sound file does not have 16-bit or 24-bit PCM samples");
            }
            known = true;
        }
        at = body + length + (length & 1U);
    }
    return fail(ErrorCode::parse, "The sound file has no samples");
}

}  // namespace dc::analog::detail

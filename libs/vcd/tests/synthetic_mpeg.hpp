// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Synthetic MPEG program streams for the dc_vcd tests and benchmarks. The streams have the pack layout of a Video CD
/// or of a Super Video CD, with correct headers and empty pictures, so that the tests run without an encoder.

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/mpeg_time.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

namespace dc::vcd::synthetic {

/// What a synthetic stream has.
struct StreamOptions {
    bool mpeg2{false};         ///< MPEG-2 packs and a sequence extension.
    u32 width{352};            ///< The width.
    u32 height{240};           ///< The height.
    u8 rate_code{4};           ///< The frame rate code: 4 is 29.97 Hz, 3 is 25 Hz.
    u8 video_id{0xE0};         ///< The video stream.
    u32 groups{4};             ///< The groups of pictures. Each has 15 pictures.
    u32 packs_per_picture{2};  ///< The video packs of each picture.
    bool sound{true};          ///< An audio pack after each picture.
    bool scan{false};          ///< A scan information block for each picture.
    usize pack_bytes{2324};    ///< The size of each pack.
};

/// The number of pictures in a group.
inline constexpr u32 kGroupPictures = 15;

/// Appends bytes.
inline void put(std::vector<u8>& out, std::initializer_list<u8> bytes) {
    out.insert(out.end(), bytes);
}

/// Appends a pack with one packet. The payload fills the pack: the rest of it has the value 0xAA.
inline void put_pack(std::vector<u8>& out, const StreamOptions& options, u8 id, std::span<const u8> payload, s64 pts) {
    const usize start = out.size();
    if (options.mpeg2) {
        put(out, {0, 0, 1, 0xBA, 0x44, 0, 4, 0, 4, 1, 0x01, 0xA9, 0xAB, 0xF8});  // 6970 x 50 bytes a second.
    } else {
        put(out, {0, 0, 1, 0xBA, 0x21, 0, 1, 0, 1, 0x80, 0x1B, 0x91});  // 3528 x 50 bytes a second.
    }
    const usize packet = out.size();
    put(out, {0, 0, 1, id, 0, 0});
    if (options.mpeg2) {
        put(out, {0x80, static_cast<u8>(pts >= 0 ? 0x80 : 0), static_cast<u8>(pts >= 0 ? 5 : 0)});
    }
    if (pts >= 0) {
        std::vector<u8> stamp(5);
        mpeg::put_pts(stamp.data(), pts);
        out.insert(out.end(), stamp.begin(), stamp.end());
    } else if (!options.mpeg2) {
        put(out, {0x0F});
    }
    out.insert(out.end(), payload.begin(), payload.end());
    out.resize(start + options.pack_bytes, 0xAA);
    endian::put_be16(&out[packet + 4], static_cast<u32>(out.size() - packet - 6));
}

/// Gives the elementary stream headers of a picture. The first picture of a group is an access point.
inline std::vector<u8> picture_headers(const StreamOptions& options, u32 picture) {
    std::vector<u8> out;
    if (picture % kGroupPictures == 0) {
        put(out, {0, 0, 1, 0xB3, static_cast<u8>(options.width >> 4U),
                  static_cast<u8>((options.width << 4U) | (options.height >> 8U)), static_cast<u8>(options.height),
                  static_cast<u8>(0x10 | options.rate_code), 0x02, 0xCE, 0xE0, 0xA0});  // 2875 x 400 bits a second.
        if (options.mpeg2) {
            put(out, {0, 0, 1, 0xB5, 0x14, 0x82, 0, 1, 0, 0});
        }
        put(out, {0, 0, 1, 0xB8, 0, 8, 0, 0});
    }
    // The type is I for the first picture of a group and P for the others.
    put(out, {0, 0, 1, 0x00, 0, static_cast<u8>(picture % kGroupPictures == 0 ? 0x08 : 0x10), 0xFF, 0xF8});
    if (options.scan) {
        put(out, {0, 0, 1, 0xB2, 0x10, 0x0E, 0, 0x80, 0x81, 0, 0x80, 0x81, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
    }
    return out;
}

/// Makes a stream.
inline std::vector<u8> make_stream(const StreamOptions& options = {}) {
    std::vector<u8> out;
    const s64 frame = options.rate_code == 3 ? 3600 : 3003;
    const u32 pictures = options.groups * kGroupPictures;
    const std::vector<u8> sound{0xFF, 0xFD, 0xB0, 0x00};  // Layer II, 224 kbit/s, 44.1 kHz, stereo.
    for (u32 i = 0; i < pictures; ++i) {
        const s64 pts = 36000 + i * frame;
        put_pack(out, options, options.video_id, picture_headers(options, i), pts);
        for (u32 p = 1; p < options.packs_per_picture; ++p) {
            put_pack(out, options, options.video_id, {}, -1);
        }
        if (options.sound) {
            put_pack(out, options, 0xC0, sound, pts);
        }
    }
    return out;
}

/// A folder for test files, which goes away at the end of the test.
class TempFolder {
public:
    /// Makes the folder.
    explicit TempFolder(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~TempFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;

    /// Writes a file and gives its path.
    std::filesystem::path file(const std::string& name, std::span<const u8> bytes) const {
        std::ofstream(path_ / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<ssize>(bytes.size()));
        return path_ / name;
    }

private:
    std::filesystem::path path_;
};

}  // namespace dc::vcd::synthetic

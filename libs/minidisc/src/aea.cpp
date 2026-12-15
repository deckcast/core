// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/aea.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

constexpr usize units_offset = 260;     // u32 little-endian: the sound units.
constexpr usize channels_offset = 264;  // u8: the channels.

/// Reads a little-endian u32 at offset.
u32 get_u32le(std::span<const u8> data, usize offset) {
    return static_cast<u32>(data[offset]) | static_cast<u32>(data[offset + 1]) << 8 |
           static_cast<u32>(data[offset + 2]) << 16 | static_cast<u32>(data[offset + 3]) << 24;
}

/// Writes a little-endian u32 at offset.
void put_u32le(std::vector<u8>& data, usize offset, u32 value) {
    for (usize i = 0; i < 4; ++i) {
        data[offset + i] = static_cast<u8>(value >> (8 * i));
    }
}

}  // namespace

/// Reads an AEA header.
Result<AeaHeader> parse_aea_header(std::span<const u8> data) {
    if (data.size() < aea_header_size) {
        return fail(ErrorCode::parse, "An AEA file has a 2048-byte header, and the data is shorter.");
    }
    if (get_u32le(data, 0) != aea_header_size) {
        return fail(ErrorCode::parse, "The data does not start with the AEA magic 00 08 00 00.");
    }
    AeaHeader header;
    const auto title = data.subspan(4, aea_title_size);
    const auto end = std::find(title.begin(), title.end(), u8{0});
    header.title.assign(title.begin(), end);
    header.units = get_u32le(data, units_offset);
    header.channels = data[channels_offset];
    if (header.channels != 1 && header.channels != 2) {
        return fail(ErrorCode::parse, "The AEA header gives " + std::to_string(header.channels) +
                                          " channels. Only 1 and 2 are permitted.");
    }
    return header;
}

/// Makes an AEA header.
Result<std::vector<u8>> make_aea_header(const AeaHeader& header) {
    if (header.channels != 1 && header.channels != 2) {
        return fail(ErrorCode::invalid_argument, "An AEA file has 1 or 2 channels.");
    }
    std::vector<u8> data(aea_header_size, 0);
    put_u32le(data, 0, static_cast<u32>(aea_header_size));
    const usize length = std::min(header.title.size(), aea_title_size - 1);
    std::copy_n(header.title.begin(), length, data.begin() + 4);
    put_u32le(data, units_offset, header.units);
    data[channels_offset] = static_cast<u8>(header.channels);
    return data;
}

/// Reads an AEA file from its bytes.
Result<AeaFile> read_aea(std::span<const u8> data) {
    auto header = parse_aea_header(data);
    if (!header) {
        return header.error();
    }
    AeaFile file;
    file.header = std::move(header).value();
    const usize body = data.size() - aea_header_size;
    const usize whole = body - body % aea_unit_size;
    if (whole != body) {
        file.warnings.push_back("The AEA data ends with " + std::to_string(body - whole) +
                                " bytes that are not a whole sound unit. They are ignored.");
    }
    file.units = data.subspan(aea_header_size, whole);
    const usize units = whole / aea_unit_size;
    if (units != file.header.units) {
        file.warnings.push_back("The AEA header gives " + std::to_string(file.header.units) +
                                " sound units, and the file has " + std::to_string(units) + ".");
        file.header.units = static_cast<u32>(units);
    }
    return file;
}

/// Makes an AEA file from a title, a channel count and the sound units.
Result<std::vector<u8>> write_aea(std::string_view title, s32 channels, std::span<const u8> units) {
    if (units.size() % aea_unit_size != 0) {
        return fail(ErrorCode::invalid_argument, "AEA sound units are 212 bytes each.");
    }
    const usize count = units.size() / aea_unit_size;
    if (channels == 2 && count % 2 != 0) {
        return fail(ErrorCode::invalid_argument, "A stereo AEA file has an even number of sound units.");
    }
    AeaHeader header;
    header.title = std::string(title);
    header.units = static_cast<u32>(count);
    header.channels = channels;
    auto data = make_aea_header(header);
    if (!data) {
        return data.error();
    }
    std::vector<u8> out = std::move(data).value();
    out.insert(out.end(), units.begin(), units.end());
    return out;
}

}  // namespace dc::minidisc

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/raw_image.hpp>

#include "raw_scan.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

using namespace detail;

namespace {

/// The byte offset of the first volume descriptor of a disc of 2048-byte sectors (sector 16).
constexpr u64 kVolumeDescriptorOffset = 16 * u64{kUserSectorBytes};

/// Tells if a file name ends with an extension, without case.
bool has_ext(const std::filesystem::path& file, std::string_view ext) {
    std::string e = file.extension().string();
    std::transform(e.begin(), e.end(), e.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return e == ext;
}

/// Finds an ISO 9660 ("\1CD001\1") or UDF ("\0BEA01\1") volume descriptor in the first bytes of a file, at sector 16
/// or later of a run of 2048-byte sectors. It gives a layout of one Mode 1 track of these sectors.
std::optional<Built> layout_from_volume(std::ifstream& in, u64 size) {
    constexpr std::array<std::string_view, 2> kMagic{std::string_view("\1CD001\1", 7),
                                                     std::string_view("\0BEA01\1", 7)};
    constexpr usize kChunk = usize{1} << 20U;
    std::vector<u8> buffer(kChunk + 8);
    const u64 limit = std::min(size, kScanWindowBytes);
    for (u64 at = kVolumeDescriptorOffset; at < limit; at += kChunk) {
        const usize got = read_at(in, at, buffer);
        if (got < 8) {
            break;
        }
        for (usize i = 0; i + 8 <= got && i < kChunk; ++i) {
            if (buffer[i] != 1 && buffer[i] != 0) {
                continue;
            }
            for (const auto magic : kMagic) {
                if (std::memcmp(buffer.data() + i, magic.data(), magic.size()) != 0) {
                    continue;
                }
                const u64 offset = at + i - kVolumeDescriptorOffset;
                u64 sectors = (size - offset) / kUserSectorBytes;
                if (magic[1] == 'C') {
                    std::array<u8, 4> blocks{};
                    if (read_at(in, at + i + 80, blocks) == blocks.size()) {
                        const u64 v =
                            blocks[0] | (u64{blocks[1]} << 8U) | (u64{blocks[2]} << 16U) | (u64{blocks[3]} << 24U);
                        if (v > 16) {
                            sectors = std::min(sectors, v);
                        }
                    }
                }
                if (sectors <= 16 || sectors > 0x7FFFFFFF) {
                    continue;
                }
                Built b;
                const auto end = static_cast<s32>(sectors);
                b.layout.sessions.push_back({1, end, 0});
                ImageTrack t;
                t.mode = TrackMode::mode1;
                t.control = kControlData;
                t.end = end;
                b.layout.tracks.push_back(t);
                ImageExtent e;
                e.count = static_cast<u32>(sectors);
                e.offset = offset;
                e.sector_bytes = kUserSectorBytes;
                e.stride = kUserSectorBytes;
                e.mode = TrackMode::mode1;
                b.extents.push_back(e);
                return b;
            }
        }
    }
    return std::nullopt;
}

/// Finds the first raw sector in the first bytes of a file and gives its offset, or nothing.
std::optional<u64> find_first_sector(std::ifstream& in, u64 size) {
    constexpr usize kChunk = usize{1} << 20U;
    std::vector<u8> buffer(kChunk + 16);
    const u64 limit = std::min(size, kScanWindowBytes);
    for (u64 at = 0; at < limit; at += kChunk) {
        const usize got = read_at(in, at, buffer);
        if (const auto found = find_cd_sync(std::span<const u8>(buffer.data(), got))) {
            if (*found < kChunk) {
                return at + *found;
            }
        }
        if (got < buffer.size()) {
            break;
        }
    }
    return std::nullopt;
}

/// Tells if the raw sector at an offset has a header that is one sector after the header at another offset.
bool next_header(std::ifstream& in, u64 first, u64 second) {
    std::array<u8, 16> a{};
    std::array<u8, 16> b{};
    if (read_at(in, first, a) != a.size() || read_at(in, second, b) != b.size()) {
        return false;
    }
    u8 mode = 0;
    const s32 la = header_of(a.data(), mode);
    const s32 lb = header_of(b.data(), mode);
    return la != kNoHeader && lb != kNoHeader && s64{lb} == s64{la} + 1;
}

/// Makes the image of a built layout of one file.
std::unique_ptr<DiscImage> image_of(Built b, const std::filesystem::path& file) {
    return std::make_unique<DiscImage>(std::move(b.layout), std::vector<std::filesystem::path>{file},
                                       std::move(b.extents));
}

/// Gives the data file of a container: for BlindWrite descriptors, the .b6i or .b5i file of the same name.
Result<std::filesystem::path> data_file_of(const std::filesystem::path& file) {
    if (!has_ext(file, ".b5t") && !has_ext(file, ".b6t")) {
        return file;
    }
    for (const char* ext : {".b6i", ".B6I", ".b5i", ".B5I"}) {
        auto data = file;
        data.replace_extension(ext);
        if (std::filesystem::exists(data)) {
            return data;
        }
    }
    return fail(ErrorCode::not_found, "The data file (.b5i or .b6i) of " + path_to_utf8(file) + " is missing");
}

/// Splits a line of a GDI file into fields: spaces separate them, quotes hold a field with spaces.
std::vector<std::string> gdi_fields(std::string_view line) {
    std::vector<std::string> fields;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        std::string field;
        if (line[i] == '"') {
            const usize close = line.find('"', i + 1);
            const usize stop = close == std::string_view::npos ? line.size() : close;
            field = std::string(line.substr(i + 1, stop - i - 1));
            i = stop + 1;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
                field.push_back(line[i++]);
            }
        }
        fields.push_back(std::move(field));
    }
    return fields;
}

/// Gives the value of a decimal field, or nothing.
std::optional<s64> number_of(const std::string& field) {
    if (field.empty() || field.size() > 12) {
        return std::nullopt;
    }
    s64 v = 0;
    for (const char c : field) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + (c - '0');
    }
    return v;
}

}  // namespace

/// The search of the scan, for sectors that are not scrambled.
std::optional<usize> find_cd_sync(std::span<const u8> bytes) noexcept {
    return find_sector(bytes, SectorForm::plain);
}

/// The packed form first, then the raw form.
std::optional<SubFormat> subchannel_format(std::span<const u8> sub) noexcept {
    if (sub.size() < kSubchannelBytes) {
        return std::nullopt;
    }
    if (parse_q(sub.data(), SubFormat::packed).lba != kNoHeader) {
        return SubFormat::packed;
    }
    if (parse_q(sub.data(), SubFormat::raw).lba != kNoHeader) {
        return SubFormat::raw;
    }
    return std::nullopt;
}

/// The header of each sector at the start of each stride.
void classify_raw_sectors(std::span<const u8> bytes, u32 stride, std::span<s32> lbas, std::span<u8> modes) noexcept {
    const usize count = std::min({bytes.size() / stride, lbas.size(), modes.size()});
    for (usize i = 0; i < count; ++i) {
        lbas[i] = header_of(bytes.data() + i * stride, modes[i]);
    }
}

/// The GDI lines, then one track for each line, in session 1 below LBA 45000 and in session 2 from it.
Result<std::unique_ptr<DiscImage>> open_gdi_image(const std::filesystem::path& gdi) {
    std::ifstream in(gdi, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(gdi));
    }
    std::string line;
    std::optional<s64> declared;
    while (!declared && std::getline(in, line)) {
        const auto f = gdi_fields(line);
        if (!f.empty()) {
            declared = number_of(f[0]);
            if (!declared) {
                return fail(ErrorCode::parse, path_to_utf8(gdi) + " does not start with the number of tracks");
            }
        }
    }
    if (!declared || *declared < 1 || *declared > 99) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has no tracks");
    }
    DiscLayout layout;
    std::vector<std::filesystem::path> files;
    std::vector<ImageExtent> extents;
    while (std::getline(in, line) && layout.tracks.size() < static_cast<usize>(*declared)) {
        const auto f = gdi_fields(line);
        if (f.empty()) {
            continue;
        }
        const auto number = number_of(f[0]);
        const auto lba = f.size() >= 5 ? number_of(f[1]) : std::nullopt;
        const auto type = f.size() >= 5 ? number_of(f[2]) : std::nullopt;
        const auto bytes = f.size() >= 5 ? number_of(f[3]) : std::nullopt;
        if (!number || !lba || !type || !bytes || *lba > 0x7FFFFFFF || (*bytes != 2352 && *bytes != 2048) ||
            *number != static_cast<s64>(layout.tracks.size()) + 1) {
            return fail(ErrorCode::parse, path_to_utf8(gdi) + " has a track line that is not valid: " + line);
        }
        const auto file = gdi.parent_path() / path_from_utf8(f[4]);
        auto size = size_of(file);
        if (!size) {
            return size.error();
        }
        const u64 sectors = size.value() / static_cast<u64>(*bytes);
        if (sectors == 0 || static_cast<u64>(*lba) + sectors > 0x7FFFFFFF) {
            return fail(ErrorCode::parse, path_to_utf8(file) + " has no whole sector");
        }
        ImageTrack t;
        t.number = static_cast<int>(*number);
        t.session = *lba >= kGdromHighDensityLba ? 2 : 1;
        t.control = *type == 4 ? kControlData : 0;
        t.mode = TrackMode::audio;
        if (*type == 4) {
            t.mode = TrackMode::mode1;
            if (*bytes == kRawSectorBytes) {
                std::ifstream data(file, std::ios::binary);
                std::array<u8, 16> head{};
                u8 mode = 0;
                if (read_at(data, 0, head) == head.size() && header_of(head.data(), mode) != kNoHeader && mode == 2) {
                    t.mode = TrackMode::mode2;
                }
            }
        }
        t.start = static_cast<s32>(*lba);
        t.pregap = t.start;
        t.end = static_cast<s32>(*lba + static_cast<s64>(sectors));
        if (!layout.tracks.empty()) {
            auto& prev = layout.tracks.back();
            if (prev.session == t.session && prev.end > t.start) {
                // The track before is longer than the gap to this track: its last sectors are not used.
                const s32 cut = prev.end - t.start;
                prev.end = t.start;
                if (prev.end <= prev.start) {
                    return fail(ErrorCode::parse, path_to_utf8(gdi) + " has tracks that overlap");
                }
                extents.back().count -= static_cast<u32>(cut);
            } else if (prev.session == t.session && prev.end < t.start) {
                t.pregap = prev.end;
            }
        }
        ImageExtent e;
        e.first = t.start;
        e.count = static_cast<u32>(sectors);
        e.file = files.size();
        e.sector_bytes = static_cast<u32>(*bytes);
        e.stride = e.sector_bytes;
        e.mode = t.mode == TrackMode::audio ? TrackMode::mode1 : t.mode;
        if (e.sector_bytes == kUserSectorBytes && t.mode == TrackMode::audio) {
            return fail(ErrorCode::parse, path_to_utf8(gdi) + " has an audio track of 2048-byte sectors");
        }
        files.push_back(file);
        extents.push_back(e);
        layout.tracks.push_back(t);
    }
    if (layout.tracks.size() != static_cast<usize>(*declared)) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has fewer tracks than it declares");
    }
    for (const auto& t : layout.tracks) {
        if (layout.sessions.empty() || layout.sessions.back().number != t.session) {
            layout.sessions.push_back({t.session, t.end, 0});
        }
        layout.sessions.back().leadout = t.end;
    }
    if (layout.sessions.front().number != 1) {
        for (auto& t : layout.tracks) {
            t.session = 1;
        }
        layout.sessions.resize(1);
        layout.sessions.front().number = 1;
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has a track layout that is not valid");
    }
    return std::make_unique<DiscImage>(std::move(layout), std::move(files), std::move(extents));
}

/// A sync at byte 0 selects 2352 or 2448 bytes from the next header; else the size and the Q channel select them.
Result<std::unique_ptr<DiscImage>> open_raw_image(const std::filesystem::path& file) {
    auto size = size_of(file);
    if (!size) {
        return size.error();
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    u32 stride = kRawSectorBytes;
    std::optional<SubFormat> sub;
    if (next_header(in, 0, kRawSubSectorBytes)) {
        stride = kRawSubSectorBytes;
    } else if (!next_header(in, 0, kRawSectorBytes) && size.value() % kRawSubSectorBytes == 0 &&
               (size.value() % kRawSectorBytes != 0 || has_ext(file, ".2448"))) {
        stride = kRawSubSectorBytes;
    }
    if (stride == kRawSubSectorBytes) {
        sub = detect_sub(in, size.value(), 0);
    }
    auto scan = scan_sectors(in, size.value(), 0, stride, sub);
    if (!scan) {
        return fail(scan.error().code, path_to_utf8(file) + ": " + scan.error().message);
    }
    std::optional<Built> built;
    if (sub) {
        built = layout_from_q(scan.value());
    }
    if (!built) {
        built = layout_from_runs(scan.value(), false);
    }
    if (!built) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " has no usable track layout");
    }
    return image_of(std::move(*built), file);
}

/// The first sync in the scan window, the stride from the next header, then the runs; else a volume descriptor.
Result<std::unique_ptr<DiscImage>> open_scanned_image(const std::filesystem::path& file) {
    auto data = data_file_of(file);
    if (!data) {
        return data.error();
    }
    auto size = size_of(data.value());
    if (!size) {
        return size.error();
    }
    std::ifstream in(data.value(), std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(data.value()));
    }
    std::optional<Built> built;
    if (const auto first = find_first_sector(in, size.value())) {
        std::optional<u32> stride;
        if (next_header(in, *first, *first + kRawSubSectorBytes)) {
            stride = kRawSubSectorBytes;
        } else if (next_header(in, *first, *first + kRawSectorBytes)) {
            stride = kRawSectorBytes;
        }
        if (stride) {
            const auto sub = *stride == kRawSubSectorBytes ? detect_sub(in, size.value(), *first) : std::nullopt;
            auto scan = scan_sectors(in, size.value(), *first, *stride, sub);
            if (!scan) {
                return fail(scan.error().code, path_to_utf8(data.value()) + ": " + scan.error().message);
            }
            if (sub) {
                built = layout_from_q(scan.value());
            }
            if (!built) {
                built = layout_from_runs(scan.value(), true);
            }
        }
    }
    if (!built) {
        built = layout_from_volume(in, size.value());
    }
    if (!built) {
        return fail(ErrorCode::parse, path_to_utf8(data.value()) +
                                          " has no sector that a scan can find: the descriptor of this container is "
                                          "not read, and its data can be compressed");
    }
    built->layout.estimated = true;
    return image_of(std::move(*built), data.value());
}

}  // namespace dc::fs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/kryoflux.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <tuple>

namespace dc::fs {
namespace {

/// The first byte of an out-of-band block.
constexpr u8 kOob = 0x0D;
/// The block that adds 10000h to the next flux interval.
constexpr u8 kOvl16 = 0x0B;
/// The block of a flux interval in three bytes.
constexpr u8 kFlux3 = 0x0C;
/// The lowest header of a one-byte flux interval.
constexpr u8 kFlux1Min = 0x0E;
/// The out-of-band type of a StreamInfo block.
constexpr u8 kOobStreamInfo = 0x01;
/// The out-of-band type of an Index block.
constexpr u8 kOobIndex = 0x02;
/// The out-of-band type of a StreamEnd block.
constexpr u8 kOobStreamEnd = 0x03;
/// The out-of-band type of a KFInfo block.
constexpr u8 kOobInfo = 0x04;
/// The out-of-band type of the end of the file.
constexpr u8 kOobEof = 0x0D;
/// The value that an Ovl16 block adds.
constexpr u64 kOverflow = 0x10000;

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Adds a little-endian 32-bit value.
void put32(std::vector<u8>& out, u32 v) {
    for (u32 i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}

/// Adds the header of an out-of-band block.
void put_oob(std::vector<u8>& out, u8 type, u32 size) {
    out.push_back(kOob);
    out.push_back(type);
    out.push_back(static_cast<u8>(size));
    out.push_back(static_cast<u8>(size >> 8U));
}

/// A flux interval and where its blocks start in the stream.
struct FluxAt {
    u32 start{0};     ///< The stream position of its first block (an Ovl16 block or the flux block).
    u32 header{0};    ///< The stream position of its flux block.
    u32 overflow{0};  ///< The Ovl16 blocks before it.
};

/// An Index block.
struct IndexAt {
    u32 position{0};  ///< The stream position of the next flux interval.
    u32 sample{0};    ///< The ticks from the previous transition to the pulse.
    u32 counter{0};   ///< The index counter.
};

/// Takes "sck=" and "ick=" from the text of a KFInfo block.
void read_clocks(const std::string& text, double& sck, double& ick) {
    /// Finds a name and reads the number after it.
    const auto value = [&text](const char* name, double& out) {
        const auto at = text.find(name);
        if (at == std::string::npos) {
            return;
        }
        const double v = std::strtod(text.c_str() + at + 4, nullptr);
        if (v > 1000.0 && v < 1e10) {
            out = v;
        }
    };
    value("sck=", sck);
    value("ick=", ick);
}

/// Gives the error of a stream that ends in the middle of a block.
Error truncated() {
    return Error{ErrorCode::parse, "The KryoFlux stream ends in the middle of a block"};
}

/// A KryoFlux track file of a dump.
struct DumpFile {
    u32 cylinder{0};             ///< The cylinder of the drive.
    u32 head{0};                 ///< The head.
    std::filesystem::path path;  ///< The file.
};

/// Reads a whole file.
Result<std::vector<u8>> read_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the KryoFlux stream file " + file.filename().string());
    }
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Gives the cylinder and the head of a track file name, or false when the name has another form.
bool parse_track_name(const std::filesystem::path& file, u32& cylinder, u32& head) {
    std::string name = file.filename().string();
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    // trackCC.H.raw: five letters, one or more digits, a dot, one digit, ".raw".
    if (name.size() < 12 || name.compare(0, 5, "track") != 0 || name.compare(name.size() - 4, 4, ".raw") != 0) {
        return false;
    }
    const std::string middle = name.substr(5, name.size() - 9);
    const auto dot = middle.find('.');
    if (dot == std::string::npos || dot == 0 || dot > 3 || middle.size() != dot + 2) {
        return false;
    }
    for (usize i = 0; i < middle.size(); ++i) {
        if (i != dot && std::isdigit(static_cast<unsigned char>(middle[i])) == 0) {
            return false;
        }
    }
    cylinder = static_cast<u32>(std::stoul(middle.substr(0, dot)));
    head = static_cast<u32>(middle[dot + 1] - '0');
    return head <= 1;
}

/// Lists the track files of the folder of a track file, sorted by cylinder and head.
std::vector<DumpFile> list_dump(const std::filesystem::path& track_file) {
    std::vector<DumpFile> files;
    std::error_code ec;
    const auto folder = track_file.has_parent_path() ? track_file.parent_path() : std::filesystem::path(".");
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        DumpFile f;
        if (entry.is_regular_file(ec) && parse_track_name(entry.path(), f.cylinder, f.head)) {
            f.path = entry.path();
            files.push_back(std::move(f));
        }
    }
    std::sort(files.begin(), files.end(), [](const DumpFile& a, const DumpFile& b) {
        return std::tie(a.cylinder, a.head) < std::tie(b.cylinder, b.head);
    });
    return files;
}

/// Decodes the MFM sectors of a track file with a cell width.
Result<std::vector<HfeSector>> decode_file(const std::filesystem::path& file, double cell_us) {
    auto bytes = read_bytes(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    auto stream = decode_kryoflux_stream(bytes.value());
    if (!stream.ok()) {
        return Error{stream.error().code, file.filename().string() + ": " + stream.error().message};
    }
    return decode_mfm_track(flux_to_cells(stream.value().track, cell_us, 0).bits);
}

/// Counts the sectors with good CRCs.
usize count_good(const std::vector<HfeSector>& sectors) {
    return static_cast<usize>(
        std::count_if(sectors.begin(), sectors.end(), [](const HfeSector& s) { return s.header_ok && s.data_ok; }));
}

}  // namespace

/// Checks the form trackCC.H.raw.
bool is_kryoflux_track_name(const std::filesystem::path& file) {
    u32 cylinder = 0;
    u32 head = 0;
    return parse_track_name(file, cylinder, head);
}

/// Reads all blocks, keeps the flux and the index pulses, then puts each pulse in place among the intervals.
Result<KryoFluxStream> decode_kryoflux_stream(std::span<const u8> s) {
    KryoFluxStream out;
    out.sample_clock = kKryoFluxSampleClock;
    out.index_clock = kKryoFluxSampleClock / 8.0;
    std::vector<FluxAt> where;
    std::vector<IndexAt> pulses;
    std::vector<u32>& flux = out.track.flux;
    flux.reserve(s.size());
    where.reserve(s.size());
    u32 position = 0;
    u32 overflow = 0;
    u32 run_start = 0;
    usize i = 0;
    while (i < s.size()) {
        const u8 b = s[i];
        if (b == kOob) {
            if (i + 4 > s.size()) {
                return truncated();
            }
            const u8 type = s[i + 1];
            if (type == kOobEof) {
                break;
            }
            const u32 size = le16(&s[i + 2]);
            if (i + 4 + size > s.size()) {
                return truncated();
            }
            const u8* data = &s[i + 4];
            switch (type) {
                case 0x00: break;
                case kOobStreamInfo:
                case kOobStreamEnd:
                    if (size < 8) {
                        return truncated();
                    }
                    if (le32(data) != position) {
                        return fail(ErrorCode::parse, "The KryoFlux stream lost data: a block is at position " +
                                                          std::to_string(le32(data)) + ", but " +
                                                          std::to_string(position) + " bytes came before it");
                    }
                    if (type == kOobStreamEnd) {
                        out.status = le32(data + 4);
                    }
                    break;
                case kOobIndex:
                    if (size < 12) {
                        return truncated();
                    }
                    pulses.push_back({le32(data), le32(data + 4), le32(data + 8)});
                    break;
                case kOobInfo: {
                    std::string text(reinterpret_cast<const char*>(data), size);
                    text.resize(std::min(text.size(), text.find('\0')));
                    if (!out.info.empty()) {
                        out.info += '\n';
                    }
                    out.info += text;
                    break;
                }
                default:
                    return fail(ErrorCode::parse,
                                "The KryoFlux stream has an unknown out-of-band block " + std::to_string(type));
            }
            i += 4 + size;
            continue;
        }
        u32 length = 1;
        if (b < 0x08) {
            length = 2;
        } else if (b <= 0x0A) {
            length = b - 0x07U;
        } else if (b == kFlux3) {
            length = 3;
        }
        if (i + length > s.size()) {
            return truncated();
        }
        if (b == kOvl16) {
            if (overflow == 0) {
                run_start = position;
            }
            ++overflow;
        } else if (b < 0x08 || b == kFlux3 || b >= kFlux1Min) {
            u32 value = b;
            if (b < 0x08) {
                value = (u32{b} << 8U) | s[i + 1];
            } else if (b == kFlux3) {
                value = (u32{s[i + 1]} << 8U) | s[i + 2];
            }
            const u64 full = value + kOverflow * overflow;
            flux.push_back(static_cast<u32>(std::min<u64>(full, 0xFFFFFFFFU)));
            where.push_back({overflow > 0 ? run_start : position, position, overflow});
            overflow = 0;
        }
        position += length;
        i += length;
    }
    read_clocks(out.info, out.sample_clock, out.index_clock);
    out.track.sample_freq = static_cast<u32>(std::llround(out.sample_clock));

    // The time of each pulse from the start: the intervals before the next flux after the pulse, the overflows of
    // that flux before the pulse, and the ticks from the previous transition.
    std::vector<u64> before(flux.size() + 1, 0);
    for (usize k = 0; k < flux.size(); ++k) {
        before[k + 1] = before[k] + flux[k];
    }
    u64 last = 0;
    for (const IndexAt& p : pulses) {
        const auto it = std::lower_bound(where.begin(), where.end(), p.position,
                                         [](const FluxAt& f, u32 pos) { return f.header < pos; });
        const auto k = static_cast<usize>(it - where.begin());
        u64 overflows = 0;
        u64 limit = before.back() + kOverflow * (overflow + 1U);
        if (k < where.size()) {
            if (p.position > it->start) {
                overflows = std::min<u64>(it->overflow, p.position - it->start);
            }
            limit = before[k + 1];
        } else if (overflow > 0 && p.position > run_start) {
            overflows = std::min<u64>(overflow, p.position - run_start);
        }
        const u64 at = std::clamp<u64>(before[k] + kOverflow * overflows + p.sample, last, limit);
        out.track.index.push_back(static_cast<u32>(std::min<u64>(at - last, 0xFFFFFFFFU)));
        out.index_counter.push_back(p.counter);
        last = at;
    }
    return out;
}

/// Writes the info, the flux blocks with their pulses, and the closing blocks.
std::vector<u8> encode_kryoflux_stream(const FluxTrack& track) {
    const double sck = kKryoFluxSampleClock;
    const double ick = sck / 8.0;
    const double scale = track.sample_freq == 0 ? 1.0 : sck / track.sample_freq;
    /// Converts a time in ticks of the track to ticks of the sample clock.
    const auto convert = [scale](u64 ticks) {
        return static_cast<u64>(std::llround(static_cast<double>(ticks) * scale));
    };

    std::vector<u8> out;
    out.reserve(track.flux.size() + 256);
    char text[96];
    const int length = std::snprintf(text, sizeof(text), "sck=%.7f, ick=%.10f", sck, ick);
    put_oob(out, kOobInfo, static_cast<u32>(length) + 1);
    out.insert(out.end(), text, text + length + 1);

    std::vector<u64> pulses;
    u64 at = 0;
    for (const u32 interval : track.index) {
        at += interval;
        pulses.push_back(convert(at));
    }
    u32 position = 0;
    usize next = 0;
    put_oob(out, kOobStreamInfo, 8);
    put32(out, position);
    put32(out, 0);
    /// Adds an Index block for the pulse at a time, given the position and the time of the previous transition.
    const auto put_index = [&out, ick, sck](u32 pos, u64 time, u64 sample) {
        put_oob(out, kOobIndex, 12);
        put32(out, pos);
        put32(out, static_cast<u32>(sample));
        put32(out, static_cast<u32>(std::llround(static_cast<double>(time) * ick / sck)));
    };
    u64 in_time = 0;
    u64 start = 0;
    for (const u32 interval : track.flux) {
        in_time += interval;
        const u64 end = convert(in_time);
        const u64 value = end - start;
        const u32 overflows = static_cast<u32>(value >> 16U);
        while (next < pulses.size() && pulses[next] < end) {
            const u64 offset = pulses[next] - start;
            const u64 skipped = std::min<u64>(offset >> 16U, overflows);
            put_index(position + static_cast<u32>(skipped), pulses[next], offset - (skipped << 16U));
            ++next;
        }
        for (u32 o = 0; o < overflows; ++o) {
            out.push_back(kOvl16);
            ++position;
        }
        const u32 rest = static_cast<u32>(value & 0xFFFFU);
        if (rest >= kFlux1Min && rest <= 0xFF) {
            out.push_back(static_cast<u8>(rest));
            position += 1;
        } else if (rest < 0x800) {
            out.push_back(static_cast<u8>(rest >> 8U));
            out.push_back(static_cast<u8>(rest));
            position += 2;
        } else {
            out.push_back(kFlux3);
            out.push_back(static_cast<u8>(rest >> 8U));
            out.push_back(static_cast<u8>(rest));
            position += 3;
        }
        start = end;
    }
    for (; next < pulses.size(); ++next) {
        put_index(position, pulses[next], pulses[next] - start);
    }
    put_oob(out, kOobStreamEnd, 8);
    put32(out, position);
    put32(out, 0);
    put_oob(out, kOobEof, 0x0D0D);
    return out;
}

/// Finds the density and the sectors on the first track, then puts the good sectors of every file in place.
Result<FloppyReport> read_kryoflux_dump(const std::filesystem::path& track_file, const std::atomic<bool>* cancel) {
    const auto files = list_dump(track_file);
    if (files.empty()) {
        return fail(ErrorCode::not_found, "The folder has no KryoFlux track files (trackCC.H.raw)");
    }
    double cell_us = 0;
    std::vector<HfeSector> first;
    for (const double c : {2.0, 1.0, 0.5}) {
        auto sectors = decode_file(files.front().path, c);
        if (!sectors.ok()) {
            return sectors.error();
        }
        if (count_good(sectors.value()) > count_good(first)) {
            first = std::move(sectors).value();
            cell_us = c;
        }
    }
    if (count_good(first) == 0) {
        return fail(ErrorCode::unsupported, "The first KryoFlux track has no MFM sectors");
    }
    std::map<u32, u32> sizes;
    u32 low = ~0U;
    u32 high = 0;
    for (const auto& s : first) {
        if (s.header_ok && s.data_ok) {
            ++sizes[s.size];
            low = std::min(low, s.sector);
            high = std::max(high, s.sector);
        }
    }
    const u32 sector_bytes = std::max_element(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
                                 return a.second < b.second;
                             })->first;
    const u32 per_track = high - low + 1;

    // Decode every file once and keep the sectors by the cylinder of their IDs.
    std::map<std::tuple<u32, u32, u32>, std::vector<u8>> good;
    std::map<std::tuple<u32, u32, u32>, std::string> bad;
    u32 cylinders = 0;
    u32 heads = 1;
    for (const auto& f : files) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The floppy job was stopped");
        }
        auto sectors = decode_file(f.path, cell_us);
        if (!sectors.ok()) {
            return sectors.error();
        }
        for (auto& s : sectors.value()) {
            if (!s.header_ok || s.size != sector_bytes || s.sector < low || s.sector > high || s.cylinder >= 100) {
                continue;
            }
            const auto key = std::make_tuple(s.cylinder, f.head, s.sector);
            if (s.data_ok) {
                cylinders = std::max(cylinders, s.cylinder + 1);
                heads = std::max(heads, f.head + 1);
                good.try_emplace(key, std::move(s.data));
                bad.erase(key);
            } else if (good.count(key) == 0) {
                bad[key] = "bad data CRC";
            }
        }
    }
    FloppyReport report;
    const usize track_bytes = usize{per_track} * sector_bytes;
    report.image.assign(track_bytes * cylinders * heads, 0);
    for (u32 c = 0; c < cylinders; ++c) {
        for (u32 h = 0; h < heads; ++h) {
            for (u32 n = low; n <= high; ++n) {
                const auto key = std::make_tuple(c, h, n);
                const auto found = good.find(key);
                if (found != good.end()) {
                    std::copy(found->second.begin(), found->second.end(),
                              report.image.begin() + static_cast<std::ptrdiff_t>((usize{c} * heads + h) * track_bytes +
                                                                                 usize{n - low} * sector_bytes));
                    continue;
                }
                const auto why = bad.find(key);
                report.bad.push_back({c, h, n, why == bad.end() ? "not found" : why->second});
            }
        }
    }
    return report;
}

/// Writes one stream file for each track side.
Result<void> write_kryoflux_dump(const std::filesystem::path& folder, u32 heads, std::span<const FluxTrack> tracks) {
    if (heads == 0 || heads > 2) {
        return fail(ErrorCode::invalid_argument, "A KryoFlux dump has one or two heads");
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    for (usize t = 0; t < tracks.size(); ++t) {
        char name[32];
        std::snprintf(name, sizeof(name), "track%02u.%u.raw", static_cast<unsigned>(t / heads),
                      static_cast<unsigned>(t % heads));
        const auto bytes = encode_kryoflux_stream(tracks[t]);
        std::ofstream out(folder / name, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            return fail(ErrorCode::io, std::string("Cannot write the KryoFlux stream file ") + name);
        }
    }
    return {};
}

/// Encodes each track side as two revolutions of MFM flux, then writes the dump.
Result<void> save_kryoflux_image(const std::filesystem::path& folder, const FloppyTrackGeometry& geometry,
                                 std::span<const u8> image) {
    const usize track_bytes = usize{geometry.sectors} * geometry.sector_bytes;
    if (image.size() != track_bytes * geometry.cylinders * geometry.heads) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of the floppy format");
    }
    const auto sck = static_cast<u32>(std::llround(kKryoFluxSampleClock));
    std::vector<FluxTrack> tracks;
    tracks.reserve(usize{geometry.cylinders} * geometry.heads);
    for (u32 c = 0; c < geometry.cylinders; ++c) {
        for (u32 h = 0; h < geometry.heads; ++h) {
            const auto track = image.subspan((usize{c} * geometry.heads + h) * track_bytes, track_bytes);
            std::vector<std::vector<u8>> sectors;
            for (u32 s = 0; s < geometry.sectors; ++s) {
                const auto data = track.subspan(usize{s} * geometry.sector_bytes, geometry.sector_bytes);
                sectors.emplace_back(data.begin(), data.end());
            }
            MfmTrackLayout layout;
            layout.cylinder = c;
            layout.head = h;
            layout.first_sector = geometry.first_sector;
            layout.sector_bytes = geometry.sector_bytes;
            layout.gap3 = geometry.gap3;
            layout.cells = geometry.track_cells;
            auto cells = encode_mfm_track(layout, sectors);
            if (!cells.ok()) {
                return cells.error();
            }
            FluxTrack t;
            t.sample_freq = sck;
            t.flux = cells_to_flux(cells.value(), geometry.cell_us, sck);
            u64 revolution = 0;
            for (const u32 f : t.flux) {
                revolution += f;
            }
            const usize once = t.flux.size();
            t.flux.reserve(once * 2);
            for (usize i = 0; i < once; ++i) {
                t.flux.push_back(t.flux[i]);
            }
            t.index = {0, static_cast<u32>(revolution)};
            tracks.push_back(std::move(t));
        }
    }
    return write_kryoflux_dump(folder, geometry.heads, tracks);
}

/// Reads the dump and keeps the image in memory.
Result<std::unique_ptr<BlockSource>> open_kryoflux_source(const std::filesystem::path& track_file) {
    auto report = read_kryoflux_dump(track_file);
    if (!report.ok()) {
        return report.error();
    }
    if (report.value().image.empty()) {
        return fail(ErrorCode::parse, "The KryoFlux dump has no sectors");
    }
    auto& image = report.value().image;
    const u32 block = image.size() % 512 == 0 ? 512 : (image.size() % 256 == 0 ? 256 : 128);
    return std::unique_ptr<BlockSource>(std::make_unique<MemorySource>(std::move(image), block));
}

}  // namespace dc::fs

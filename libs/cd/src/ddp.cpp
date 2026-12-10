// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/path.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ddp.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>

namespace dc::cd {

namespace {

constexpr std::size_t id_size = 128;
constexpr std::size_t map_packet_size = 128;
constexpr std::size_t pq_packet_size = 64;
constexpr std::int32_t max_sectors = 100 * 60 * 75;

/// Writes text into a record at a position. The caller makes sure that the text fits.
void put(std::vector<std::uint8_t>& record, std::size_t pos, std::string_view text) {
    std::copy(text.begin(), text.end(), record.begin() + static_cast<std::ptrdiff_t>(pos));
}

/// Writes a number right-aligned into a field of a record, with spaces before the digits.
void put_number(std::vector<std::uint8_t>& record, std::size_t pos, std::size_t length, std::int64_t value) {
    const std::string digits = std::to_string(value);
    put(record, pos + length - digits.size(), digits);
}

/// Writes a number with two digits, with a zero before one digit.
void put_two_digits(std::vector<std::uint8_t>& record, std::size_t pos, std::int32_t value) {
    record[pos] = static_cast<std::uint8_t>('0' + value / 10);
    record[pos + 1] = static_cast<std::uint8_t>('0' + value % 10);
}

/// Reads a field of a record as text.
std::string field(std::span<const std::uint8_t> record, std::size_t pos, std::size_t length) {
    return {record.begin() + static_cast<std::ptrdiff_t>(pos),
            record.begin() + static_cast<std::ptrdiff_t>(pos + length)};
}

/// Removes the spaces and NUL characters at the start and the end of a text.
std::string trim(std::string text) {
    const auto keep = [](char c) { return c != ' ' && c != '\0' && c != '\r' && c != '\n' && c != '\t'; };
    const auto first = std::find_if(text.begin(), text.end(), keep);
    const auto last = std::find_if(text.rbegin(), text.rend(), keep).base();
    return first < last ? std::string(first, last) : std::string{};
}

/// Reads a numeric field. A field with only spaces gives the fallback value.
std::optional<std::int64_t> number(std::span<const std::uint8_t> record, std::size_t pos, std::size_t length,
                                   std::int64_t fallback) {
    const std::string text = trim(field(record, pos, length));
    if (text.empty()) {
        return fallback;
    }
    std::int64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + (c - '0');
    }
    return value;
}

/// Gives a text in upper case (ASCII only).
std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

/// Gives a text in lower case (ASCII only).
std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/// Tells if a text has only hexadecimal digits.
bool is_hex(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c); });
}

/// Tells if a name from a fileset can be the name of a file in the directory: 1 to 255 printable
/// ASCII characters, with no path separator, and not "." or "..". A damaged map stream or checksum
/// file can have other names, which must not reach a file outside the directory or a text
/// conversion that fails.
bool is_plain_file_name(std::string_view name) {
    if (name.empty() || name.size() > 255 || name == "." || name == "..") {
        return false;
    }
    return std::all_of(name.begin(), name.end(),
                       [](char c) { return c >= 0x20 && c <= 0x7E && c != '/' && c != '\\' && c != ':'; });
}

/// Finds a file in a directory by its name, in any case. The exact name is tried first. A name that
/// is not a plain file name is not found.
std::optional<std::filesystem::path> find_file(const std::filesystem::path& directory, std::string_view name) {
    if (!is_plain_file_name(name)) {
        return std::nullopt;
    }
    std::error_code ec;
    const std::filesystem::path exact = directory / path_from_utf8(name);
    if (std::filesystem::is_regular_file(exact, ec)) {
        return exact;
    }
    const std::string wanted = upper(std::string(name));
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (entry.is_regular_file(ec) && upper(path_to_utf8(entry.path().filename())) == wanted) {
            return entry.path();
        }
    }
    return std::nullopt;
}

/// Reads a whole file.
Result<std::vector<std::uint8_t>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return data;
}

/// The checksums of one written file.
struct FileChecksum {
    std::string name;        ///< The file name.
    std::string md5;         ///< The MD5, in lower-case hexadecimal digits.
    std::uint32_t crc32{0};  ///< The CRC-32.
};

/// Writes a whole file and gives its checksums.
Result<FileChecksum> write_file(const std::filesystem::path& directory, std::string_view name,
                                std::span<const std::uint8_t> data) {
    const std::filesystem::path file = directory / path_from_utf8(name);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
    }
    Md5 md5;
    md5.update(data);
    Crc32 crc;
    crc.update(data);
    return FileChecksum{std::string(name), md5.finish_hex(), crc.value()};
}

/// Gives the bytes of a text.
std::vector<std::uint8_t> to_bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// Gives a CRC-32 as 8 upper-case hexadecimal digits.
std::string crc_hex(std::uint32_t value) {
    std::array<char, 9> text{};
    std::snprintf(text.data(), text.size(), "%08X", static_cast<unsigned>(value));
    return text.data();
}

/// Makes one map stream packet. The numeric fields that are below 0 are written as spaces.
std::vector<std::uint8_t> map_packet(std::string_view dst, std::int64_t dsl, std::string_view sub, std::string_view dsi,
                                     bool main_data, std::int32_t pre2, std::string_view trk) {
    std::vector<std::uint8_t> packet(map_packet_size, ' ');
    put(packet, 0, "VVVM");
    put(packet, 4, dst);
    put_number(packet, 14, 8, dsl);
    put(packet, 30, sub);
    if (main_data) {
        put(packet, 38, "DA");
        put(packet, 40, "7");
        put(packet, 41, "1");
        put_number(packet, 46, 4, pre2);
    }
    put(packet, 55, trk);
    put(packet, 71, " 17");
    put(packet, 74, dsi);
    return packet;
}

/// Makes one PQ packet.
std::vector<std::uint8_t> pq_packet(std::string_view track, std::int32_t index, std::int32_t time, std::string_view c1,
                                    std::string_view isrc, std::string_view upc) {
    std::vector<std::uint8_t> packet(pq_packet_size, ' ');
    put(packet, 0, "VVVS");
    put(packet, 4, track);
    put_two_digits(packet, 6, index);
    put_two_digits(packet, 10, time / (60 * 75));
    put_two_digits(packet, 12, (time / 75) % 60);
    put_two_digits(packet, 14, time % 75);
    put(packet, 16, c1);
    put(packet, 20, isrc);
    put(packet, 32, upc);
    return packet;
}

/// Gives the control flags (C1) of a track.
std::string control_flags(const BurnTrack& track) {
    const int value = (track.pre_emphasis ? 1 : 0) + (track.copy_permitted ? 2 : 0);
    return std::string(1, static_cast<char>('0' + value)) + "1";
}

/// One packet of a PQ file, as parse_ddp_pq() reads it.
struct PqEntry {
    int track{0};          ///< The track number. 0 is the lead-in.
    int index{0};          ///< The index.
    std::int32_t time{0};  ///< The time in sectors.
    std::string c1;        ///< The control flags.
    std::string isrc;      ///< The ISRC, or empty.
};

/// Reads the main data stream and the other streams from a map stream.
struct MapStreams {
    std::string main_data;            ///< DSI of the main data.
    std::int64_t dsl{0};              ///< DSL of the main data, in sectors.
    std::int64_t dss{0};              ///< DSS of the main data.
    std::int64_t pre2{0};             ///< PRE2 of the main data.
    std::string pq;                   ///< DSI of the PQ file.
    std::int64_t pq_length{-1};       ///< DSL of the PQ file, in bytes.
    std::string cd_text;              ///< DSI of the CD-TEXT file, or empty.
    std::int64_t cd_text_length{-1};  ///< DSL of the CD-TEXT file, in bytes.
};

/// Reads a map stream.
Result<MapStreams> parse_map(std::span<const std::uint8_t> map) {
    MapStreams out;
    int main_count = 0;
    for (std::size_t pos = 0; pos + map_packet_size <= map.size(); pos += map_packet_size) {
        const auto packet = map.subspan(pos, map_packet_size);
        if (field(packet, 0, 4) != "VVVM") {
            continue;
        }
        const std::string dst = field(packet, 4, 2);
        const std::string sub = field(packet, 30, 8);
        const std::string dsi = trim(field(packet, 74, 17));
        const auto dsl = number(packet, 14, 8, 0);
        if (!dsl) {
            return fail(ErrorCode::parse, "The map stream has a DSL that is not a number");
        }
        if (dst == "D0") {
            ++main_count;
            if (field(packet, 38, 2) != "DA") {
                return fail(ErrorCode::unsupported, "The main data is not audio (CDM is not DA)");
            }
            const auto dss = number(packet, 22, 8, 0);
            const auto pre2 = number(packet, 46, 4, 0);
            if (!dss || !pre2) {
                return fail(ErrorCode::parse, "The map stream has a DSS or PRE2 that is not a number");
            }
            out.main_data = dsi;
            out.dsl = *dsl;
            out.dss = *dss;
            out.pre2 = *pre2;
        } else if (dst == "S0" && sub == "PQ DESCR") {
            out.pq = dsi;
            out.pq_length = *dsl;
        } else if (dst == "S0" && trim(sub) == "CDTEXT") {
            out.cd_text = dsi;
            out.cd_text_length = *dsl;
        }
    }
    if (main_count == 0) {
        return fail(ErrorCode::parse, "The map stream has no main data stream");
    }
    if (main_count > 1) {
        return fail(ErrorCode::unsupported, "The map stream has more than one main data stream");
    }
    if (out.pq.empty()) {
        return fail(ErrorCode::parse, "The map stream has no PQ descriptor");
    }
    return out;
}

/// Reads a CD-TEXT file into the layout, or adds a warning.
void read_cd_text(std::vector<std::uint8_t> data, DdpImage& image) {
    if (data.size() % cd_text_pack_size == 1 && data.back() == 0) {
        data.pop_back();
    }
    if (data.size() % cd_text_pack_size != 0) {
        image.warnings.push_back("The CD-TEXT file has an incomplete pack at its end");
        data.resize(data.size() - data.size() % cd_text_pack_size);
    }
    std::vector<std::uint8_t> response(4);
    const std::size_t length = data.size() + 2;
    if (length > 0xFFFF) {
        image.warnings.push_back("The CD-TEXT file is too large and was ignored");
        return;
    }
    response[0] = static_cast<std::uint8_t>(length >> 8U);
    response[1] = static_cast<std::uint8_t>(length & 0xFFU);
    response.insert(response.end(), data.begin(), data.end());
    auto text = parse_cd_text(response);
    if (!text.ok() || text.value().blocks.empty()) {
        image.warnings.push_back("The CD-TEXT file has no text that can be read");
        return;
    }
    if (text.value().bad_packs > 0) {
        image.warnings.push_back("The CD-TEXT file has " + std::to_string(text.value().bad_packs) +
                                 " packs with a bad CRC");
    }
    image.layout.cd_text = std::move(text).value();
}

/// Calculates the MD5 or the CRC-32 of a file, as lower-case hexadecimal digits.
Result<std::string> file_checksum(const std::filesystem::path& file, bool crc) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(file));
    }
    Md5 md5;
    Crc32 crc32;
    std::vector<char> buffer(1U << 20U);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(in.gcount());
        const std::span<const std::uint8_t> part(reinterpret_cast<const std::uint8_t*>(buffer.data()), count);
        if (crc) {
            crc32.update(part);
        } else {
            md5.update(part);
        }
    }
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return crc ? lower(crc_hex(crc32.value())) : md5.finish_hex();
}

/// One line of a checksum file.
struct ChecksumLine {
    std::string file;      ///< The file name.
    std::string checksum;  ///< The checksum, in lower case.
};

/// Splits a text into lines, without the line ends.
std::vector<std::string> split_lines(std::span<const std::uint8_t> data) {
    std::vector<std::string> lines;
    std::string line;
    for (const std::uint8_t b : data) {
        if (b == '\n') {
            lines.push_back(trim(line));
            line.clear();
        } else {
            line += static_cast<char>(b);
        }
    }
    lines.push_back(trim(line));
    return lines;
}

/// Reads the lines of an MD5 file. A file with one line of only 32 hexadecimal digits gives the MD5 of
/// the main data.
std::vector<ChecksumLine> parse_md5_file(std::span<const std::uint8_t> data, const std::string& main_data) {
    std::vector<ChecksumLine> out;
    std::vector<std::string> lines = split_lines(data);
    std::erase_if(lines, [](const std::string& line) { return line.empty(); });
    if (lines.size() == 1 && lines[0].size() == 32 && is_hex(lines[0])) {
        out.push_back({main_data, lower(lines[0])});
        return out;
    }
    for (const std::string& line : lines) {
        if (line[0] == '#' || line[0] == ';' || line.size() < 34 || !is_hex(std::string_view(line).substr(0, 32)) ||
            line[32] != ' ') {
            continue;
        }
        std::size_t name = 33;
        if (line[name] == ' ' || line[name] == '*' || line[name] == '-') {
            ++name;
        }
        const std::string file = trim(line.substr(name));
        if (!file.empty()) {
            out.push_back({file, lower(line.substr(0, 32))});
        }
    }
    return out;
}

/// Reads the lines of a CRC-32 file in INI format.
std::vector<ChecksumLine> parse_crc_file(std::span<const std::uint8_t> data) {
    std::vector<ChecksumLine> out;
    for (const std::string& line : split_lines(data)) {
        const std::size_t equal = line.rfind('=');
        if (line.empty() || line[0] == '[' || line[0] == ';' || equal == std::string::npos) {
            continue;
        }
        const std::string file = trim(line.substr(0, equal));
        const std::string value = trim(line.substr(equal + 1));
        if (!file.empty() && value.size() == 8 && is_hex(value)) {
            out.push_back({file, lower(value)});
        }
    }
    return out;
}

/// Gives the name of the main data file of a fileset, or IMAGE.DAT when the map stream cannot be read.
std::string main_data_name(const std::filesystem::path& directory) {
    if (const auto file = find_file(directory, ddp_map_name)) {
        auto data = read_file(*file);
        if (data.ok()) {
            auto map = parse_map(data.value());
            if (map.ok()) {
                return map.value().main_data;
            }
        }
    }
    return std::string(ddp_main_data_name);
}

/// Adds a warning to a list when the list does not have the same warning.
void add_warning(std::vector<std::string>& warnings, std::string warning) {
    if (std::find(warnings.begin(), warnings.end(), warning) == warnings.end()) {
        warnings.push_back(std::move(warning));
    }
}

}  // namespace

/// Makes the DDPID record of a fileset.
Result<std::vector<std::uint8_t>> make_ddp_id(const DiscLayout& layout, std::string_view master_id) {
    if (master_id.size() > 48 ||
        !std::all_of(master_id.begin(), master_id.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7E; })) {
        return fail(ErrorCode::invalid_argument, "The master identifier must be 48 printable ASCII characters or less");
    }
    std::vector<std::uint8_t> record(id_size, ' ');
    put(record, 0, "DDP 2.00");
    put(record, 8, layout.mcn);
    put(record, 38, master_id);
    put(record, 87, "CD");
    return record;
}

/// Makes the PQ file of a fileset.
std::vector<std::uint8_t> make_ddp_pq(const DiscLayout& layout, std::int32_t first_pregap) {
    std::vector<std::uint8_t> out;
    const auto add = [&out](const std::vector<std::uint8_t>& packet) {
        out.insert(out.end(), packet.begin(), packet.end());
    };
    const std::string first_c1 = layout.tracks.empty() ? std::string("01") : control_flags(layout.tracks[0]);
    add(pq_packet("00", 0, 0, first_c1, "", layout.mcn));
    std::int32_t time = first_pregap;
    for (std::size_t t = 0; t < layout.tracks.size(); ++t) {
        const BurnTrack& track = layout.tracks[t];
        std::array<char, 3> number{};
        std::snprintf(number.data(), number.size(), "%02d", static_cast<int>(t + 1));
        const std::string c1 = control_flags(track);
        std::string isrc = track.isrc;
        if (t == 0 && first_pregap > 0) {
            add(pq_packet(number.data(), 0, 0, c1, isrc, ""));
            isrc.clear();
        } else if (track.pregap > 0) {
            add(pq_packet(number.data(), 0, time, c1, isrc, ""));
            isrc.clear();
        }
        time += track.pregap;
        add(pq_packet(number.data(), 1, time, c1, isrc, ""));
        for (std::size_t i = 0; i < track.indexes.size(); ++i) {
            add(pq_packet(number.data(), static_cast<std::int32_t>(i + 2), time + track.indexes[i], c1, "", ""));
        }
        time += track.sectors;
    }
    add(pq_packet("AA", 1, time, first_c1, "", ""));
    return out;
}

/// Reads a PQ file.
Result<DdpPq> parse_ddp_pq(std::span<const std::uint8_t> pq) {
    DdpPq out;
    std::vector<PqEntry> entries;
    std::optional<std::int32_t> lead_out;
    std::int32_t previous_time = -1;
    int previous_index = -1;
    for (std::size_t pos = 0; pos + pq_packet_size <= pq.size(); pos += pq_packet_size) {
        const auto packet = pq.subspan(pos, pq_packet_size);
        if (field(packet, 0, 4) != "VVVS") {
            continue;
        }
        const std::string track_text = field(packet, 4, 2);
        if (track_text == "A0" || track_text == "A1") {
            continue;
        }
        const auto minutes = number(packet, 10, 2, -1);
        const auto seconds = number(packet, 12, 2, -1);
        const auto frames = number(packet, 14, 2, -1);
        if (!minutes || !seconds || !frames || *minutes < 0 || *seconds < 0 || *seconds > 59 || *frames < 0 ||
            *frames > 74) {
            return fail(ErrorCode::parse, "The PQ file has a bad time");
        }
        const auto time = static_cast<std::int32_t>((*minutes * 60 + *seconds) * 75 + *frames);
        const std::string upc = trim(field(packet, 32, 13));
        if (!upc.empty() && out.layout.mcn.empty()) {
            out.layout.mcn = upc;
        } else if (!upc.empty() && upc != out.layout.mcn) {
            return fail(ErrorCode::parse, "The PQ file has more than one UPC/EAN");
        }
        if (time < previous_time || (time == previous_time && previous_index != 0)) {
            return fail(ErrorCode::parse, "The times of the PQ file do not increase");
        }
        if (track_text == "AA" || track_text == "A2") {
            lead_out = time;
            break;
        }
        const auto track = number(packet, 4, 2, -1);
        const auto index = number(packet, 6, 2, -1);
        if (!track || !index || *track < 0 || *track > 99 || *index < 0 || *index > 99) {
            return fail(ErrorCode::parse, "The PQ file has a bad track or index number");
        }
        previous_time = time;
        previous_index = static_cast<int>(*index);
        if (*track == 0) {
            previous_index = 0;
            continue;
        }
        entries.push_back(PqEntry{static_cast<int>(*track), static_cast<int>(*index), time, field(packet, 16, 2),
                                  trim(field(packet, 20, 12))});
    }
    if (!lead_out) {
        return fail(ErrorCode::parse, "The PQ file has no lead-out packet");
    }
    if (entries.empty()) {
        return fail(ErrorCode::parse, "The PQ file has no track");
    }
    if (entries.front().track == 1 && entries.front().index == 0 && entries.front().time != 0) {
        return fail(ErrorCode::parse, "Index 0 of track 1 does not start at time 0");
    }

    // Group the packets by track.
    std::vector<std::vector<PqEntry>> tracks;
    for (const PqEntry& entry : entries) {
        if (tracks.empty() || entry.track != tracks.back().front().track) {
            if (entry.track != static_cast<int>(tracks.size()) + 1) {
                return fail(ErrorCode::parse, "The track numbers of the PQ file are not 1, 2, 3 and so on");
            }
            if (entry.index > 1) {
                return fail(ErrorCode::parse,
                            "Track " + std::to_string(entry.track) + " does not start with index 0 or 1");
            }
            tracks.emplace_back();
        } else if (entry.index <= tracks.back().back().index) {
            return fail(ErrorCode::parse, "The indexes of track " + std::to_string(entry.track) + " do not increase");
        }
        tracks.back().push_back(entry);
    }

    for (std::size_t t = 0; t < tracks.size(); ++t) {
        const auto& packets = tracks[t];
        const auto one = std::find_if(packets.begin(), packets.end(), [](const PqEntry& e) { return e.index == 1; });
        const std::string name = "Track " + std::to_string(t + 1);
        if (one == packets.end()) {
            return fail(ErrorCode::parse, name + " has no index 1");
        }
        BurnTrack track;
        const std::int32_t start = one->time;
        const std::int32_t end = t + 1 < tracks.size() ? tracks[t + 1].front().time : *lead_out;
        track.sectors = end - start;
        if (t == 0) {
            out.first_pregap = start;
        } else if (packets.front().index == 0) {
            track.pregap = start - packets.front().time;
        }
        for (auto it = std::next(one); it != packets.end(); ++it) {
            track.indexes.push_back(it->time - start);
        }
        for (const PqEntry& entry : packets) {
            if (!entry.isrc.empty()) {
                if (!track.isrc.empty() && track.isrc != entry.isrc) {
                    return fail(ErrorCode::parse, name + " has more than one ISRC");
                }
                track.isrc = entry.isrc;
            }
        }
        const std::string& c1 = one->c1;
        if (c1.size() != 2 || c1[0] < '0' || c1[0] > '9' || (c1[1] != '1' && c1[1] != 'S')) {
            return fail(ErrorCode::parse, name + " has bad control flags");
        }
        const int flags = c1[0] - '0';
        if ((flags & 4) != 0) {
            return fail(ErrorCode::unsupported, name + " is a data track");
        }
        if ((flags & 8) != 0) {
            return fail(ErrorCode::unsupported, name + " has four-channel audio");
        }
        track.pre_emphasis = (flags & 1) != 0;
        track.copy_permitted = (flags & 2) != 0 && c1[1] != 'S';
        if (c1[1] == 'S') {
            out.warnings.push_back(name + " uses SCMS: digital copy is not permitted");
        }
        if (track.sectors < 300) {
            out.warnings.push_back(name + " is shorter than 4 seconds");
        }
        out.layout.tracks.push_back(std::move(track));
    }
    if (out.first_pregap < 150) {
        out.warnings.push_back("The pregap of track 1 is shorter than 2 seconds");
    }
    out.lead_out = *lead_out;
    // A reader keeps a bad value, for example an ISRC with a bad character, and tells the user.
    auto valid = validate_layout(out.layout);
    if (!valid.ok()) {
        add_warning(out.warnings, valid.error().message);
    }
    return out;
}

/// Writes a DDP fileset into a directory.
Result<void> write_ddp(const std::filesystem::path& directory, const DiscLayout& layout, const BurnSource& source,
                       const DdpWriteOptions& options, const BurnProgress& progress) {
    auto valid = validate_layout(layout);
    if (!valid.ok()) {
        return valid;
    }
    const std::int32_t audio_sectors = layout_sectors(layout);
    if (ddp_first_pregap + audio_sectors >= max_sectors) {
        return fail(ErrorCode::invalid_argument, "A DDP fileset must be shorter than 100 minutes");
    }
    auto id = make_ddp_id(layout, options.master_id);
    if (!id.ok()) {
        return id.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (!std::filesystem::is_directory(directory, ec)) {
        return fail(ErrorCode::io, "Cannot make the directory " + path_to_utf8(directory));
    }

    std::vector<FileChecksum> checksums;
    const auto pq = make_ddp_pq(layout, ddp_first_pregap);
    std::vector<std::uint8_t> cd_text;
    if (layout.cd_text) {
        cd_text = encode_cd_text(*layout.cd_text).value();
    }
    const std::int32_t total = ddp_first_pregap + audio_sectors;

    std::vector<std::uint8_t> map = map_packet("D0", total, "", ddp_main_data_name, true, ddp_first_pregap, "");
    const auto add_packet = [&map](const std::vector<std::uint8_t>& packet) {
        map.insert(map.end(), packet.begin(), packet.end());
    };
    add_packet(map_packet("S0", static_cast<std::int64_t>(pq.size()), "PQ DESCR", ddp_pq_name, false, 0, ""));
    if (!cd_text.empty()) {
        add_packet(
            map_packet("S0", static_cast<std::int64_t>(cd_text.size()), "CDTEXT  ", ddp_cd_text_name, false, 0, "00"));
    }

    for (const auto& [name, data] :
         std::initializer_list<std::pair<std::string_view, const std::vector<std::uint8_t>*>>{
             {ddp_id_name, &id.value()}, {ddp_map_name, &map}, {ddp_pq_name, &pq}}) {
        auto written = write_file(directory, name, *data);
        if (!written.ok()) {
            return written.error();
        }
        checksums.push_back(std::move(written).value());
    }
    if (!cd_text.empty()) {
        auto written = write_file(directory, ddp_cd_text_name, cd_text);
        if (!written.ok()) {
            return written.error();
        }
        checksums.push_back(std::move(written).value());
    }

    // The main data: the pregap of track 1 as silence, then the audio stream.
    const std::filesystem::path main_file = directory / path_from_utf8(ddp_main_data_name);
    std::ofstream out(main_file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(main_file));
    }
    Md5 md5;
    Crc32 crc;
    std::vector<std::uint8_t> buffer(static_cast<std::size_t>(ddp_first_pregap) * sector_bytes, 0);
    const auto emit = [&](std::span<const std::uint8_t> part) {
        out.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(part.size()));
        md5.update(part);
        crc.update(part);
    };
    emit(buffer);
    constexpr std::int32_t sectors_per_part = 75;
    buffer.resize(static_cast<std::size_t>(sectors_per_part) * sector_bytes);
    for (std::int32_t s = 0; s < audio_sectors; s += sectors_per_part) {
        const std::int32_t count = std::min(sectors_per_part, audio_sectors - s);
        const std::span<std::uint8_t> part(buffer.data(), static_cast<std::size_t>(count) * sector_bytes);
        auto got = source(part);
        if (!got.ok()) {
            return got;
        }
        emit(part);
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(main_file));
        }
        if (progress && !progress(static_cast<double>(s + count) / static_cast<double>(audio_sectors))) {
            return fail(ErrorCode::conflict, "The DDP write was cancelled");
        }
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(main_file));
    }
    checksums.push_back(FileChecksum{std::string(ddp_main_data_name), md5.finish_hex(), crc.value()});

    if (options.checksums) {
        std::string md5_text;
        std::string crc_text = "[CRC32 Checksum]\r\n";
        for (const FileChecksum& file : checksums) {
            md5_text += file.md5 + "  " + file.name + "\r\n";
            crc_text += file.name + "=" + crc_hex(file.crc32) + "\r\n";
        }
        auto written_md5 = write_file(directory, ddp_md5_name, to_bytes(md5_text));
        if (!written_md5.ok()) {
            return written_md5.error();
        }
        auto written_crc = write_file(directory, ddp_crc32_name, to_bytes(crc_text));
        if (!written_crc.ok()) {
            return written_crc.error();
        }
    }
    return {};
}

/// Reads a DDP fileset from a directory.
Result<DdpImage> read_ddp(const std::filesystem::path& directory) {
    const auto id_file = find_file(directory, ddp_id_name);
    if (!id_file) {
        return fail(ErrorCode::not_found, "The directory has no DDPID file");
    }
    auto id = read_file(*id_file);
    if (!id.ok()) {
        return id.error();
    }
    if (id.value().size() < id_size) {
        return fail(ErrorCode::parse, "The DDPID file is shorter than 128 bytes");
    }
    DdpImage image;
    image.level = field(id.value(), 0, 8);
    if (image.level != "DDP 1.00" && image.level != "DDP 1.01" && image.level != "DDP 2.00" &&
        image.level != "DDP 2.10") {
        return fail(ErrorCode::parse, "The DDPID file has an unknown DDP level");
    }
    if (image.level == "DDP 2.00" || image.level == "DDP 2.10") {
        const std::string type = trim(field(id.value(), 87, 2));
        if (!type.empty() && type != "CD") {
            return fail(ErrorCode::unsupported, "The fileset is not for a CD");
        }
    }
    const std::string id_upc = trim(field(id.value(), 8, 13));
    image.master_id = trim(field(id.value(), 38, 48));

    const auto map_file = find_file(directory, ddp_map_name);
    if (!map_file) {
        return fail(ErrorCode::not_found, "The directory has no DDPMS file");
    }
    auto map_data = read_file(*map_file);
    if (!map_data.ok()) {
        return map_data.error();
    }
    auto map = parse_map(map_data.value());
    if (!map.ok()) {
        return map.error();
    }
    const MapStreams& streams = map.value();

    const auto pq_file = find_file(directory, streams.pq);
    if (!pq_file) {
        return fail(ErrorCode::not_found, "The PQ file " + streams.pq + " is missing");
    }
    auto pq_data = read_file(*pq_file);
    if (!pq_data.ok()) {
        return pq_data.error();
    }
    if (streams.pq_length >= 0 && static_cast<std::size_t>(streams.pq_length) != pq_data.value().size()) {
        image.warnings.push_back("The PQ file has a different length than the map stream gives");
    }
    auto pq = parse_ddp_pq(pq_data.value());
    if (!pq.ok()) {
        return pq.error();
    }
    image.layout = std::move(pq.value().layout);
    image.first_pregap = pq.value().first_pregap;
    for (auto& warning : pq.value().warnings) {
        image.warnings.push_back(std::move(warning));
    }
    if (streams.dss + streams.dsl != pq.value().lead_out) {
        return fail(ErrorCode::parse, "The main data does not end at the lead-out of the PQ file");
    }
    if (streams.dss > image.first_pregap) {
        return fail(ErrorCode::unsupported, "The main data starts after index 1 of track 1");
    }
    if (streams.pre2 > 0 && streams.dss + streams.pre2 != image.first_pregap) {
        image.warnings.push_back("PRE2 of the map stream does not agree with the PQ file");
    }
    image.main_data_start = static_cast<std::int32_t>(streams.dss);

    if (image.layout.mcn.empty() && !id_upc.empty()) {
        image.layout.mcn = id_upc;
        image.warnings.push_back("The UPC/EAN is only in DDPID, not in the PQ file");
    } else if (!id_upc.empty() && id_upc != image.layout.mcn) {
        image.warnings.push_back("The UPC/EAN of DDPID is not the same as in the PQ file");
    }

    const auto main_file = find_file(directory, streams.main_data);
    if (!main_file) {
        return fail(ErrorCode::not_found, "The main data file " + streams.main_data + " is missing");
    }
    image.main_data = *main_file;
    std::error_code ec;
    const auto size = std::filesystem::file_size(*main_file, ec);
    const auto expected = static_cast<std::uintmax_t>(streams.dsl) * sector_bytes;
    if (ec || size < expected) {
        return fail(ErrorCode::parse, "The main data file is shorter than the map stream gives");
    }
    if (size > expected) {
        image.warnings.push_back("The main data file is longer than the map stream gives");
    }

    if (!streams.cd_text.empty()) {
        const auto text_file = find_file(directory, streams.cd_text);
        if (!text_file) {
            return fail(ErrorCode::not_found, "The CD-TEXT file " + streams.cd_text + " is missing");
        }
        auto text = read_file(*text_file);
        if (!text.ok()) {
            return text.error();
        }
        read_cd_text(std::move(text).value(), image);
    }

    auto valid = validate_layout(image.layout);
    if (!valid.ok()) {
        add_warning(image.warnings, valid.error().message);
    }
    return image;
}

/// Gives a source of the audio stream of a fileset from LBA 0.
Result<BurnSource> ddp_audio_source(const DdpImage& image) {
    auto in = std::make_shared<std::ifstream>(image.main_data, std::ios::binary);
    if (!*in) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(image.main_data));
    }
    const auto offset = static_cast<std::streamoff>(image.first_pregap - image.main_data_start) *
                        static_cast<std::streamoff>(sector_bytes);
    in->seekg(offset);
    BurnSource source = [in](std::span<std::uint8_t> part) -> Result<void> {
        in->read(reinterpret_cast<char*>(part.data()), static_cast<std::streamsize>(part.size()));
        if (static_cast<std::size_t>(in->gcount()) != part.size()) {
            return fail(ErrorCode::io, "The main data file ended too early");
        }
        return {};
    };
    return source;
}

/// Checks the files of a fileset against its checksum files.
Result<std::vector<DdpChecksum>> verify_ddp_checksums(const std::filesystem::path& directory) {
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (entry.is_regular_file(ec)) {
            files.push_back(entry.path());
        }
    }
    if (ec) {
        return fail(ErrorCode::io, "Cannot list " + path_to_utf8(directory));
    }
    std::sort(files.begin(), files.end());
    const std::string main_data = main_data_name(directory);
    std::vector<DdpChecksum> out;
    bool found = false;
    for (const auto& file : files) {
        const std::string name = path_to_utf8(file.filename());
        const bool md5 = lower(path_to_utf8(file.extension())) == ".md5";
        if (!md5 && std::filesystem::file_size(file, ec) > 65536) {
            continue;
        }
        auto data = read_file(file);
        if (!data.ok()) {
            return data.error();
        }
        const auto lines = split_lines(data.value());
        const bool crc = !md5 && !lines.empty() && upper(lines.front()) == "[CRC32 CHECKSUM]";
        if (!md5 && !crc) {
            continue;
        }
        found = true;
        const auto entries = md5 ? parse_md5_file(data.value(), main_data) : parse_crc_file(data.value());
        for (const ChecksumLine& line : entries) {
            DdpChecksum check{name, line.file, line.checksum, "", false};
            if (const auto target = find_file(directory, line.file)) {
                auto actual = file_checksum(*target, crc);
                if (!actual.ok()) {
                    return actual.error();
                }
                check.actual = actual.value();
                check.ok = check.actual == check.expected;
            }
            out.push_back(std::move(check));
        }
    }
    if (!found) {
        return fail(ErrorCode::not_found, "The directory has no checksum file");
    }
    return out;
}

}  // namespace dc::cd

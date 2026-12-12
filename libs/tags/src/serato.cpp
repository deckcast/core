// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The Serato DJ data in tags. The layouts are from the public serato-tags notes:
// https://github.com/Holzhaus/serato-tags (docs/serato_markers2.md, docs/serato_beatgrid.md and
// docs/fileformats.md).

#include <deckcast/tags/serato.hpp>

#include <aifffile.h>
#include <fileref.h>
#include <flacfile.h>
#include <generalencapsulatedobjectframe.h>
#include <id3v2tag.h>
#include <mp4file.h>
#include <mp4tag.h>
#include <mpegfile.h>
#include <tbytevector.h>
#include <tbytevectorlist.h>
#include <tstring.h>
#include <tstringlist.h>
#include <wavfile.h>
#include <xiphcomment.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <string_view>
#include <system_error>

namespace dc::tags {

namespace {

/// The first two bytes of a markers tag and of its decoded data.
constexpr std::array<std::uint8_t, 2> markers_version{0x01, 0x01};

/// The first two bytes of a beat grid tag.
constexpr std::array<std::uint8_t, 2> beatgrid_version{0x01, 0x00};

/// The shortest content of a markers tag that Serato writes. Shorter content gets null bytes.
constexpr std::size_t markers_min_size = 470;

/// The base64 alphabet.
constexpr std::string_view base64_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// Gives the value of a base64 character, or -1.
int base64_value(char c) noexcept {
    const auto at = base64_chars.find(c);
    return at == std::string_view::npos ? -1 : static_cast<int>(at);
}

/// Decodes base64 text. Line ends and padding are ignored. A text with one character after the last
/// full group, which Serato can write, is read as if an 'A' follows. Gives nothing for other
/// characters.
std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view text) {
    std::string clean;
    clean.reserve(text.size());
    for (const char c : text) {
        if (c == '\n' || c == '\r' || c == '=') {
            continue;
        }
        if (base64_value(c) < 0) {
            return std::nullopt;
        }
        clean.push_back(c);
    }
    if (clean.size() % 4 == 1) {
        clean.push_back('A');
    }
    std::vector<std::uint8_t> out;
    out.reserve(clean.size() * 3 / 4);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char c : clean) {
        buffer = (buffer << 6) | static_cast<std::uint32_t>(base64_value(c));
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFFU));
        }
    }
    return out;
}

/// Encodes bytes as base64 without padding, with a line end after each 72 characters, as Serato
/// writes the markers tag.
std::string base64_encode(std::span<const std::uint8_t> bytes) {
    std::string out;
    std::uint32_t buffer = 0;
    int bits = 0;
    std::size_t line = 0;
    const auto put = [&](char c) {
        if (line == 72) {
            out.push_back('\n');
            line = 0;
        }
        out.push_back(c);
        ++line;
    };
    for (const auto b : bytes) {
        buffer = (buffer << 8) | b;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            put(base64_chars[(buffer >> bits) & 0x3FU]);
        }
    }
    if (bits > 0) {
        put(base64_chars[(buffer << (6 - bits)) & 0x3FU]);
    }
    return out;
}

/// Reads a big-endian 32-bit number. The caller checks the size.
std::uint32_t be32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    return (std::uint32_t{bytes[at]} << 24U) | (std::uint32_t{bytes[at + 1]} << 16U) |
           (std::uint32_t{bytes[at + 2]} << 8U) | std::uint32_t{bytes[at + 3]};
}

/// Reads a big-endian 24-bit RGB colour. The caller checks the size.
std::uint32_t be24(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    return (std::uint32_t{bytes[at]} << 16U) | (std::uint32_t{bytes[at + 1]} << 8U) | std::uint32_t{bytes[at + 2]};
}

/// Appends a big-endian 32-bit number.
void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (const unsigned shift : {24U, 16U, 8U, 0U}) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

/// Appends a big-endian 24-bit colour.
void put24(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (const unsigned shift : {16U, 8U, 0U}) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

/// Reads the text that ends with a null byte, from a position. Gives the text to the end when no
/// null byte follows.
std::string c_string(std::span<const std::uint8_t> bytes, std::size_t at) {
    std::string out;
    for (std::size_t i = at; i < bytes.size() && bytes[i] != 0; ++i) {
        out.push_back(static_cast<char>(bytes[i]));
    }
    return out;
}

/// Reads one entry of the decoded markers data into data.
void read_entry(std::string_view type, std::span<const std::uint8_t> body, SeratoData& data) {
    if (type == "CUE" && body.size() >= 13) {
        data.cues.push_back({body[1], be32(body, 2), be24(body, 7), c_string(body, 12)});
    } else if (type == "LOOP" && body.size() >= 21) {
        data.loops.push_back(
            {body[1], be32(body, 2), be32(body, 6), be24(body, 15), body[19] != 0, c_string(body, 20)});
    } else if (type == "COLOR" && body.size() >= 4) {
        data.track_color = be24(body, 1);
    } else if (type == "BPMLOCK" && !body.empty()) {
        data.beat_grid_locked = body[0] != 0;
    }
}

/// Appends one entry: the type, a null byte, the size and the body.
void put_entry(std::vector<std::uint8_t>& out, std::string_view type, const std::vector<std::uint8_t>& body) {
    out.insert(out.end(), type.begin(), type.end());
    out.push_back(0);
    put32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
}

/// Gives the bytes of a TagLib byte vector.
std::span<const std::uint8_t> bytes_of(const TagLib::ByteVector& v) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(v.data()), v.size()};
}

/// Takes the tag content out of the envelope of FLAC and MP4: base64 text that decodes to a MIME
/// type, a null byte, the tag name and the content. Gives nothing for text that is not in that
/// form, or for another tag name.
std::optional<std::vector<std::uint8_t>> unwrap(std::string_view text, std::string_view name) {
    auto decoded = base64_decode(text);
    if (!decoded) {
        return std::nullopt;
    }
    const std::span<const std::uint8_t> bytes(*decoded);
    std::size_t at = 0;
    const auto skip_string = [&]() {
        while (at < bytes.size() && bytes[at] != 0) {
            ++at;
        }
        return at++ < bytes.size();
    };
    if (!skip_string()) {
        return std::nullopt;
    }
    if (at < bytes.size() && bytes[at] == 0) {
        ++at;
    }
    const auto name_start = at;
    if (!skip_string()) {
        return std::nullopt;
    }
    const std::string_view found(reinterpret_cast<const char*>(bytes.data() + name_start), at - 1 - name_start);
    if (found != name) {
        return std::nullopt;
    }
    return std::vector<std::uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
}

/// The contents of the two Serato tags of a file.
struct RawTags {
    std::optional<std::vector<std::uint8_t>> markers;  ///< The "Serato Markers2" content.
    std::optional<std::vector<std::uint8_t>> grid;     ///< The "Serato BeatGrid" content.
    bool damaged{false};                               ///< A tag of FLAC or MP4 is not in its envelope.
};

/// Takes a tag out of its envelope into a slot, or marks the tags as damaged.
void store(std::optional<std::vector<std::uint8_t>>& slot, const std::string& text, std::string_view name,
           RawTags& raw) {
    slot = unwrap(text, name);
    if (!slot) {
        raw.damaged = true;
    }
}

/// Reads the GEOB frames of an ID3v2 tag.
void read_id3(const TagLib::ID3v2::Tag* tag, RawTags& raw) {
    if (tag == nullptr) {
        return;
    }
    const auto& map = tag->frameListMap();
    const auto it = map.find("GEOB");
    if (it == map.end()) {
        return;
    }
    for (const auto* frame : it->second) {
        const auto* geob = dynamic_cast<const TagLib::ID3v2::GeneralEncapsulatedObjectFrame*>(frame);
        if (geob == nullptr) {
            continue;
        }
        const auto description = geob->description();
        const auto object = bytes_of(geob->object());
        if (description == "Serato Markers2") {
            raw.markers.emplace(object.begin(), object.end());
        } else if (description == "Serato BeatGrid") {
            raw.grid.emplace(object.begin(), object.end());
        }
    }
}

/// Reads the first value of a list of texts as UTF-8.
std::string first_text(const TagLib::StringList& list) {
    return list.isEmpty() ? std::string() : list.front().to8Bit(true);
}

/// Reads the Vorbis comments of a FLAC file.
void read_xiph(const TagLib::Ogg::XiphComment* comment, RawTags& raw) {
    if (comment == nullptr) {
        return;
    }
    const auto& map = comment->fieldListMap();
    if (const auto it = map.find("SERATO_MARKERS_V2"); it != map.end()) {
        store(raw.markers, first_text(it->second), "Serato Markers2", raw);
    }
    if (const auto it = map.find("SERATO_BEATGRID"); it != map.end()) {
        store(raw.grid, first_text(it->second), "Serato BeatGrid", raw);
    }
}

/// Gives the text of an MP4 freeform item, from a text item or a binary item.
std::string mp4_text(const TagLib::MP4::Item& item) {
    if (const auto texts = item.toStringList(); !texts.isEmpty()) {
        return texts.front().to8Bit(true);
    }
    if (const auto data = item.toByteVectorList(); !data.isEmpty()) {
        return std::string(data.front().data(), data.front().size());
    }
    return {};
}

/// Reads the freeform atoms of an MP4 file.
void read_mp4(const TagLib::MP4::Tag* tag, RawTags& raw) {
    if (tag == nullptr) {
        return;
    }
    if (tag->contains("----:com.serato.dj:markersv2")) {
        store(raw.markers, mp4_text(tag->item("----:com.serato.dj:markersv2")), "Serato Markers2", raw);
    }
    if (tag->contains("----:com.serato.dj:beatgrid")) {
        store(raw.grid, mp4_text(tag->item("----:com.serato.dj:beatgrid")), "Serato BeatGrid", raw);
    }
}

}  // namespace

/// Reads the base64 data of a markers tag and its entries.
Result<void> decode_serato_markers2(std::span<const std::uint8_t> content, SeratoData& data) {
    if (content.size() < 2 || content[0] != markers_version[0] || content[1] != markers_version[1]) {
        return fail(ErrorCode::parse, "The Serato markers tag has an unknown version.");
    }
    std::size_t end = 2;
    while (end < content.size() && content[end] != 0) {
        ++end;
    }
    const auto decoded = base64_decode(std::string_view(reinterpret_cast<const char*>(content.data() + 2), end - 2));
    if (!decoded || decoded->size() < 2 || (*decoded)[0] != markers_version[0] || (*decoded)[1] != markers_version[1]) {
        return fail(ErrorCode::parse, "The Serato markers tag does not hold markers data.");
    }
    const std::span<const std::uint8_t> bytes(*decoded);
    std::size_t at = 2;
    while (at < bytes.size() && bytes[at] != 0) {
        const auto type = c_string(bytes, at);
        at += type.size() + 1;
        if (at + 4 > bytes.size()) {
            return fail(ErrorCode::parse, "A Serato marker entry is cut off.");
        }
        const auto size = be32(bytes, at);
        at += 4;
        if (size > bytes.size() - at) {
            return fail(ErrorCode::parse, "A Serato marker entry is longer than the tag.");
        }
        read_entry(type, bytes.subspan(at, size), data);
        at += size;
    }
    data.has_markers = true;
    return {};
}

/// Writes the entries of the data, then the base64 text, then null bytes to the size that Serato
/// writes.
std::vector<std::uint8_t> encode_serato_markers2(const SeratoData& data) {
    std::vector<std::uint8_t> inner(markers_version.begin(), markers_version.end());
    if (data.track_color) {
        std::vector<std::uint8_t> body{0};
        put24(body, *data.track_color);
        put_entry(inner, "COLOR", body);
    }
    for (const auto& cue : data.cues) {
        std::vector<std::uint8_t> body{0, cue.index};
        put32(body, cue.position_ms);
        body.push_back(0);
        put24(body, cue.color);
        body.insert(body.end(), {0, 0});
        body.insert(body.end(), cue.name.begin(), cue.name.end());
        body.push_back(0);
        put_entry(inner, "CUE", body);
    }
    for (const auto& loop : data.loops) {
        std::vector<std::uint8_t> body{0, loop.index};
        put32(body, loop.start_ms);
        put32(body, loop.end_ms);
        body.insert(body.end(), {0xFF, 0xFF, 0xFF, 0xFF, 0x00});
        put24(body, loop.color);
        body.push_back(0);
        body.push_back(loop.locked ? 1 : 0);
        body.insert(body.end(), loop.name.begin(), loop.name.end());
        body.push_back(0);
        put_entry(inner, "LOOP", body);
    }
    put_entry(inner, "BPMLOCK", {static_cast<std::uint8_t>(data.beat_grid_locked ? 1 : 0)});
    inner.push_back(0);
    const auto text = base64_encode(inner);
    std::vector<std::uint8_t> out(markers_version.begin(), markers_version.end());
    out.insert(out.end(), text.begin(), text.end());
    out.push_back(0);
    if (out.size() < markers_min_size) {
        out.resize(markers_min_size, 0);
    }
    return out;
}

/// Reads the header, the markers and the footer byte of a beat grid tag.
Result<std::vector<SeratoGridMarker>> decode_serato_beatgrid(std::span<const std::uint8_t> content) {
    if (content.size() < 6 || content[0] != beatgrid_version[0] || content[1] != beatgrid_version[1]) {
        return fail(ErrorCode::parse, "The Serato beat grid tag has an unknown version.");
    }
    const auto count = be32(content, 2);
    if (count > (content.size() - 6) / 8) {
        return fail(ErrorCode::parse, "The Serato beat grid tag is cut off.");
    }
    std::vector<SeratoGridMarker> out;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t at = 6 + std::size_t{i} * 8;
        SeratoGridMarker marker;
        marker.position_s = std::bit_cast<float>(be32(content, at));
        if (i + 1 == count) {
            marker.bpm = std::bit_cast<float>(be32(content, at + 4));
        } else {
            marker.beats_to_next = be32(content, at + 4);
        }
        out.push_back(marker);
    }
    return out;
}

/// Writes the header, the markers and a footer byte of 0.
std::vector<std::uint8_t> encode_serato_beatgrid(const std::vector<SeratoGridMarker>& markers) {
    std::vector<std::uint8_t> out(beatgrid_version.begin(), beatgrid_version.end());
    put32(out, static_cast<std::uint32_t>(markers.size()));
    for (std::size_t i = 0; i < markers.size(); ++i) {
        put32(out, std::bit_cast<std::uint32_t>(markers[i].position_s));
        put32(out, i + 1 == markers.size() ? std::bit_cast<std::uint32_t>(markers[i].bpm) : markers[i].beats_to_next);
    }
    out.push_back(0);
    return out;
}

/// Gives the BPM of the last marker, or the beats to the next marker over the time to it.
double serato_grid_bpm(const std::vector<SeratoGridMarker>& markers, std::size_t index) noexcept {
    if (index >= markers.size()) {
        return 0.0;
    }
    if (index + 1 == markers.size()) {
        return markers[index].bpm;
    }
    const double span = static_cast<double>(markers[index + 1].position_s) - markers[index].position_s;
    return span > 0.0 ? markers[index].beats_to_next * 60.0 / span : 0.0;
}

/// Opens the file with TagLib and reads the Serato tags of its format.
Result<SeratoData> read_serato_data(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return fail(ErrorCode::not_found, "The file does not exist: " + file.string());
    }
    TagLib::FileRef ref(file.c_str(), false);
    if (ref.isNull()) {
        return fail(ErrorCode::unsupported,
                    "The format of the file is not supported or the file is damaged: " + file.string());
    }
    RawTags raw;
    auto* f = ref.file();
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(f)) {
        read_id3(mpeg->hasID3v2Tag() ? mpeg->ID3v2Tag() : nullptr, raw);
    } else if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(f)) {
        read_id3(wav->hasID3v2Tag() ? wav->ID3v2Tag() : nullptr, raw);
    } else if (auto* aiff = dynamic_cast<TagLib::RIFF::AIFF::File*>(f)) {
        read_id3(aiff->hasID3v2Tag() ? aiff->tag() : nullptr, raw);
    } else if (auto* flac = dynamic_cast<TagLib::FLAC::File*>(f)) {
        read_xiph(flac->hasXiphComment() ? flac->xiphComment() : nullptr, raw);
    } else if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(f)) {
        read_mp4(mp4->hasMP4Tag() ? mp4->tag() : nullptr, raw);
    }
    if (raw.damaged) {
        return fail(ErrorCode::parse, "A Serato tag of the file is damaged: " + file.string());
    }
    SeratoData data;
    if (raw.markers) {
        if (auto ok = decode_serato_markers2(*raw.markers, data); !ok) {
            return ok.error();
        }
    }
    if (raw.grid) {
        auto grid = decode_serato_beatgrid(*raw.grid);
        if (!grid) {
            return grid.error();
        }
        data.beat_grid = std::move(grid).value();
    }
    return data;
}

}  // namespace dc::tags

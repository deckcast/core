// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

namespace dc::fs {

namespace {

/// Gives a text in lower case.
std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

/// Removes the spaces and the tabs at the start and at the end of a text.
std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

/// The sections of an INI file: the section names and the keys in lower case.
using Ini = std::map<std::string, std::map<std::string, std::string>>;

/// Parses INI text. Lines without a section or without '=' are ignored.
Ini parse_ini(std::string_view text) {
    Ini ini;
    std::string section;
    while (!text.empty()) {
        const usize end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            section = lower(trim(line.substr(1, line.size() - 2)));
            ini[section];
            continue;
        }
        const usize eq = line.find('=');
        if (section.empty() || eq == std::string_view::npos) {
            continue;
        }
        ini[section][lower(trim(line.substr(0, eq)))] = std::string(trim(line.substr(eq + 1)));
    }
    return ini;
}

/// Gives a number of a section: decimal, or hexadecimal with 0x.
std::optional<s64> number(const Ini& ini, const std::string& section, const std::string& key) {
    const auto s = ini.find(section);
    if (s == ini.end()) {
        return std::nullopt;
    }
    const auto k = s->second.find(key);
    if (k == s->second.end() || k->second.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const std::string& v = k->second;
    const bool hex = v.size() > 2 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X');
    const long long n = std::strtoll(v.c_str() + (hex ? 2 : 0), &end, hex ? 16 : 10);
    if (end == v.c_str() + (hex ? 2 : 0)) {
        return std::nullopt;
    }
    return static_cast<s64>(n);
}

/// Gives a text of a section, or empty.
std::string text_of(const Ini& ini, const std::string& section, const std::string& key) {
    const auto s = ini.find(section);
    if (s == ini.end()) {
        return {};
    }
    const auto k = s->second.find(key);
    return k == s->second.end() ? std::string{} : k->second;
}

/// Gives the first file that exists of a name with each extension.
std::optional<std::filesystem::path> sibling(std::filesystem::path base, std::initializer_list<const char*> exts) {
    for (const char* ext : exts) {
        base.replace_extension(ext);
        if (std::filesystem::exists(base)) {
            return base;
        }
    }
    return std::nullopt;
}

/// One TOC entry of a CCD file.
struct Entry {
    int session{1};  ///< The session.
    int point{0};    ///< The point: 1 to 99 for a track, A0h, A1h, A2h, B0h, C0h, ...
    int adr{1};      ///< The ADR.
    u8 control{0};   ///< The control bits.
    s32 plba{0};     ///< The PMIN, PSEC and PFRAME address as an LBA.
    u8 pmin{0};      ///< PMIN.
    u8 psec{0};      ///< PSEC.
};

}  // namespace

/// Reads the TOC entries and the [TRACK n] sections, then maps the IMG file from LBA 0.
Result<std::unique_ptr<DiscImage>> open_clonecd(const std::filesystem::path& ccd) {
    std::ifstream in(ccd, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(ccd));
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    const Ini ini = parse_ini(buffer.str());
    if (ini.find("clonecd") == ini.end() && ini.find("disc") == ini.end()) {
        return fail(ErrorCode::parse, path_to_utf8(ccd) + " is not a CloneCD control file");
    }
    const s64 count = number(ini, "disc", "tocentries").value_or(0);
    std::vector<Entry> entries;
    for (s64 i = 0; i < count && i < 1000; ++i) {
        const std::string name = "entry " + std::to_string(i);
        if (ini.find(name) == ini.end()) {
            continue;
        }
        Entry e;
        e.session = static_cast<int>(number(ini, name, "session").value_or(1));
        e.point = static_cast<int>(number(ini, name, "point").value_or(0));
        e.adr = static_cast<int>(number(ini, name, "adr").value_or(1));
        e.control = static_cast<u8>(number(ini, name, "control").value_or(0));
        e.pmin = static_cast<u8>(number(ini, name, "pmin").value_or(0));
        e.psec = static_cast<u8>(number(ini, name, "psec").value_or(0));
        const auto pframe = static_cast<u8>(number(ini, name, "pframe").value_or(0));
        e.plba = static_cast<s32>(number(ini, name, "plba").value_or(msf_to_lba(e.pmin, e.psec, pframe)));
        entries.push_back(e);
    }

    DiscLayout layout;
    layout.catalog = text_of(ini, "disc", "catalog");
    for (const auto& e : entries) {
        if (e.adr != 1) {
            continue;
        }
        if (e.point == 0xA2) {
            layout.sessions.push_back({e.session, e.plba, 0});
        }
    }
    std::sort(layout.sessions.begin(), layout.sessions.end(),
              [](const ImageSession& a, const ImageSession& b) { return a.number < b.number; });
    for (const auto& e : entries) {
        if (e.adr == 1 && e.point == 0xA0) {
            if (const auto s = layout.session_index(e.session)) {
                layout.sessions[*s].disc_type = e.psec;
            }
        }
    }
    for (const auto& e : entries) {
        if (e.adr != 1 || e.point < 1 || e.point > 99) {
            continue;
        }
        ImageTrack t;
        t.number = e.point;
        t.session = e.session;
        t.control = static_cast<u8>(e.control & 0x0FU);
        t.start = e.plba;
        t.pregap = e.plba;
        const std::string section = "track " + std::to_string(e.point);
        const s64 mode = number(ini, section, "mode").value_or((t.control & kControlData) != 0 ? 1 : 0);
        t.mode = mode == 0 ? TrackMode::audio : mode == 2 ? TrackMode::mode2 : TrackMode::mode1;
        t.isrc = text_of(ini, section, "isrc");
        if (const auto i0 = number(ini, section, "index 0")) {
            t.pregap = static_cast<s32>(*i0);
        }
        for (int k = 2; k < 100; ++k) {
            const auto ik = number(ini, section, "index " + std::to_string(k));
            if (!ik) {
                break;
            }
            t.indexes.push_back(static_cast<s32>(*ik));
        }
        layout.tracks.push_back(std::move(t));
    }
    std::sort(layout.tracks.begin(), layout.tracks.end(),
              [](const ImageTrack& a, const ImageTrack& b) { return a.number < b.number; });
    // The stored sectors of each session (the first stored sector), and the 150-sector pregap of the first track of
    // a later session, which the IMG file does not hold.
    std::vector<s32> stored_first;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        auto& t = layout.tracks[i];
        if (i == 0 || layout.tracks[i - 1].session != t.session) {
            stored_first.push_back(i == 0 ? 0 : t.pregap);
            if (i != 0) {
                t.pregap = std::min(t.pregap, t.start - static_cast<s32>(kSectorAddressOffset));
            }
        }
    }
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        auto& t = layout.tracks[i];
        const auto s = layout.session_index(t.session);
        if (!s) {
            return fail(ErrorCode::parse, "Track " + std::to_string(t.number) + " has no lead-out (point A2h)");
        }
        t.end = layout.sessions[*s].leadout;
        if (i + 1 < layout.tracks.size() && layout.tracks[i + 1].session == t.session) {
            t.end = layout.tracks[i + 1].pregap;
        }
    }
    const auto ids = ini.find("cdtext");
    if (ids != ini.end()) {
        const s64 packs = number(ini, "cdtext", "entries").value_or(0);
        for (s64 i = 0; i < packs && i < 10000; ++i) {
            std::istringstream hex(text_of(ini, "cdtext", "entry " + std::to_string(i)));
            std::array<u8, 18> pack{};
            usize n = 0;
            std::string byte;
            while (n < 16 && hex >> byte) {
                pack[n++] = static_cast<u8>(std::strtoul(byte.c_str(), nullptr, 16));
            }
            if (n != 16) {
                break;
            }
            const u16 crc = cd_crc16(std::span<const u8>(pack.data(), 16));
            pack[16] = static_cast<u8>(crc >> 8U);
            pack[17] = static_cast<u8>(crc & 0xFFU);
            layout.cd_text.insert(layout.cd_text.end(), pack.begin(), pack.end());
        }
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(ccd) + " has no usable TOC");
    }

    const auto img = sibling(ccd, {".img", ".IMG", ".Img"});
    if (!img) {
        return fail(ErrorCode::not_found, "Cannot find the IMG file of " + path_to_utf8(ccd));
    }
    std::error_code error;
    const u64 img_sectors = std::filesystem::file_size(*img, error) / kRawSectorBytes;
    if (error || img_sectors == 0) {
        return fail(ErrorCode::parse, path_to_utf8(*img) + " has no whole 2352-byte sector");
    }
    std::vector<std::filesystem::path> files{*img};
    std::optional<usize> sub_file;
    if (const auto sub = sibling(ccd, {".sub", ".SUB", ".Sub"})) {
        const u64 sub_bytes = std::filesystem::file_size(*sub, error);
        if (!error && sub_bytes >= img_sectors * kSubchannelBytes) {
            files.push_back(*sub);
            sub_file = 1;
        }
    }
    // An IMG file as large as the disc holds all sectors from LBA 0 (also the sectors between the sessions).
    // Otherwise it holds the sessions one after the other: each one from its first stored sector to its lead-out.
    std::vector<ImageExtent> extents;
    if (img_sectors >= static_cast<u64>(layout.end()) || layout.sessions.size() == 1) {
        ImageExtent e;
        e.count = static_cast<u32>(std::min<u64>(img_sectors, 0x7FFFFFFF));
        e.sub_file = sub_file;
        extents.push_back(e);
    } else {
        u64 at = 0;
        for (usize s = 0; s < layout.sessions.size() && s < stored_first.size(); ++s) {
            ImageExtent e;
            e.first = stored_first[s];
            e.count = static_cast<u32>(std::max(layout.sessions[s].leadout - e.first, 0));
            e.offset = at * kRawSectorBytes;
            e.sub_file = sub_file;
            e.sub_offset = at * kSubchannelBytes;
            extents.push_back(e);
            at += e.count;
        }
    }
    return std::make_unique<DiscImage>(std::move(layout), std::move(files), std::move(extents));
}

namespace {

/// Gives the first sector of a track that a CloneCD IMG file holds: the pregap, but not the 150 sectors at the start
/// of the pregap of the first track of a later session.
s32 stored_from(const DiscLayout& layout, const ImageTrack& t) {
    const auto i = static_cast<usize>(&t - layout.tracks.data());
    const bool session_start = i > 0 && layout.tracks[i - 1].session != t.session;
    if (session_start && t.start - t.pregap >= static_cast<s32>(kSectorAddressOffset)) {
        return t.pregap + static_cast<s32>(kSectorAddressOffset);
    }
    return t.pregap;
}

/// Gives the first stored sector of the next session when lba is at or after the lead-out of a session and before
/// that sector, or lba.
s32 next_session_start(const DiscLayout& layout, s32 lba) {
    for (usize i = 1; i < layout.tracks.size(); ++i) {
        const auto& t = layout.tracks[i];
        if (t.session == layout.tracks[i - 1].session) {
            continue;
        }
        const s32 from = stored_from(layout, t);
        if (lba >= layout.tracks[i - 1].end && lba < from) {
            return from;
        }
    }
    return lba;
}

}  // namespace

/// [CloneCD], [Disc], [CDText], [Session n], [Entry n] (A0h, A1h, A2h, the tracks, and B0h before another
/// session), then [TRACK n].
std::string format_ccd(const DiscLayout& layout) {
    std::ostringstream out;
    out << "[CloneCD]\r\nVersion=3\r\n";
    std::vector<Entry> entries;
    for (usize s = 0; s < layout.sessions.size(); ++s) {
        const auto& session = layout.sessions[s];
        std::vector<const ImageTrack*> tracks;
        for (const auto& t : layout.tracks) {
            if (t.session == session.number) {
                tracks.push_back(&t);
            }
        }
        if (tracks.empty()) {
            continue;
        }
        const u8 first_control = tracks.front()->control;
        const u8 last_control = tracks.back()->control;
        entries.push_back({session.number, 0xA0, 1, first_control,
                           msf_to_lba(static_cast<u8>(tracks.front()->number), session.disc_type, 0),
                           static_cast<u8>(tracks.front()->number), session.disc_type});
        entries.push_back({session.number, 0xA1, 1, last_control,
                           msf_to_lba(static_cast<u8>(tracks.back()->number), 0, 0),
                           static_cast<u8>(tracks.back()->number), 0});
        const auto leadout = lba_to_msf(session.leadout);
        entries.push_back({session.number, 0xA2, 1, last_control, session.leadout, leadout[0], leadout[1]});
        for (const auto* t : tracks) {
            const auto msf = lba_to_msf(t->start);
            entries.push_back({session.number, t->number, 1, t->control, t->start, msf[0], msf[1]});
        }
        if (s + 1 < layout.sessions.size()) {
            // B0h: the start of the next program area (in A) and the end of the disc (79:59:74).
            entries.push_back({session.number, 0xB0, 5, last_control, msf_to_lba(79, 59, 74), 79, 59});
        }
    }
    out << "[Disc]\r\nTocEntries=" << entries.size() << "\r\nSessions=" << layout.sessions.size()
        << "\r\nDataTracksScrambled=0\r\nCDTextLength=" << layout.cd_text.size() << "\r\n";
    if (!layout.catalog.empty()) {
        out << "CATALOG=" << layout.catalog << "\r\n";
    }
    if (!layout.cd_text.empty()) {
        const usize packs = layout.cd_text.size() / 18;
        out << "[CDText]\r\nEntries=" << packs << "\r\n";
        for (usize i = 0; i < packs; ++i) {
            out << "Entry " << i << "=";
            for (usize b = 0; b < 16; ++b) {
                char hex[4];
                std::snprintf(hex, sizeof hex, "%02x", layout.cd_text[i * 18 + b]);
                out << hex << (b + 1 < 16 ? " " : "");
            }
            out << "\r\n";
        }
    }
    for (const auto& session : layout.sessions) {
        u8 mode = 0;
        for (const auto& t : layout.tracks) {
            if (t.session == session.number) {
                mode = t.mode == TrackMode::audio ? 0 : t.mode == TrackMode::mode1 ? 1 : 2;
                break;
            }
        }
        out << "[Session " << session.number << "]\r\nPreGapMode=" << int{mode} << "\r\nPreGapSubC=0\r\n";
    }
    for (usize i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        s32 alba = -kLbaOffset;
        std::array<u8, 3> a{0, 0, 0};
        if (e.point == 0xB0) {
            // The A address of B0h is the start of the program area of the next session: its first pregap.
            for (const auto& t : layout.tracks) {
                if (t.session > e.session) {
                    alba = t.pregap;
                    a = lba_to_msf(alba);
                    break;
                }
            }
        }
        const auto p = lba_to_msf(e.plba);
        char point[8];
        std::snprintf(point, sizeof point, "0x%02x", static_cast<unsigned>(e.point));
        char adr[8];
        std::snprintf(adr, sizeof adr, "0x%02x", static_cast<unsigned>(e.adr));
        char control[8];
        std::snprintf(control, sizeof control, "0x%02x", static_cast<unsigned>(e.control));
        const bool pointer = e.point >= 0xA0;
        out << "[Entry " << i << "]\r\nSession=" << e.session << "\r\nPoint=" << point << "\r\nADR=" << adr
            << "\r\nControl=" << control << "\r\nTrackNo=0\r\nAMin=" << int{a[0]} << "\r\nASec=" << int{a[1]}
            << "\r\nAFrame=" << int{a[2]} << "\r\nALBA=" << alba
            << "\r\nZero=0\r\nPMin=" << int{pointer && e.point != 0xA2 && e.point != 0xB0 ? e.pmin : p[0]}
            << "\r\nPSec=" << int{pointer && e.point != 0xA2 && e.point != 0xB0 ? e.psec : p[1]}
            << "\r\nPFrame=" << int{pointer && e.point != 0xA2 && e.point != 0xB0 ? u8{0} : p[2]}
            << "\r\nPLBA=" << e.plba << "\r\n";
    }
    for (const auto& t : layout.tracks) {
        out << "[TRACK " << t.number << "]\r\nMODE="
            << (t.mode == TrackMode::audio   ? 0
                : t.mode == TrackMode::mode1 ? 1
                                             : 2)
            << "\r\n";
        if (!t.isrc.empty()) {
            out << "ISRC=" << t.isrc << "\r\n";
        }
        // Each track after track 1 gets INDEX 0, also when it is the same as INDEX 1: libmirage takes a missing
        // INDEX 0 as 0, and makes a pregap of all sectors before INDEX 1.
        const s32 index0 = stored_from(layout, t);
        if (index0 < t.start || &t != &layout.tracks.front()) {
            out << "INDEX 0=" << index0 << "\r\n";
        }
        out << "INDEX 1=" << t.start << "\r\n";
        for (usize k = 0; k < t.indexes.size(); ++k) {
            out << "INDEX " << k + 2 << "=" << t.indexes[k] << "\r\n";
        }
    }
    return out.str();
}

/// Writes the IMG and SUB files in runs of up to 64 sectors, then the CCD file, then renames all three.
Result<void> write_clonecd(const std::filesystem::path& ccd, DiscImage& image, const std::function<void(f64)>& progress,
                           const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    if (layout.tracks.front().start < 0) {
        return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
    }
    auto img_path = ccd;
    img_path.replace_extension(".img");
    auto sub_path = ccd;
    sub_path.replace_extension(".sub");
    const auto temp = [](const std::filesystem::path& p) {
        auto t = p;
        t += ".part";
        return t;
    };
    std::ofstream img(temp(img_path), std::ios::binary | std::ios::trunc);
    std::ofstream sub(temp(sub_path), std::ios::binary | std::ios::trunc);
    if (!img || !sub) {
        return fail(ErrorCode::io, "Cannot write next to " + path_to_utf8(ccd));
    }
    const auto remove_parts = [&] {
        img.close();
        sub.close();
        std::error_code ignored;
        std::filesystem::remove(temp(img_path), ignored);
        std::filesystem::remove(temp(sub_path), ignored);
        std::filesystem::remove(temp(ccd), ignored);
    };
    constexpr u32 kRun = 64;
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    std::vector<u8> subs(usize{kRun} * kSubchannelBytes);
    const s32 end = layout.end();
    for (s32 lba = 0; lba < end;) {
        if (cancel != nullptr && cancel->load()) {
            remove_parts();
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        // The IMG file does not hold the sectors from the lead-out of a session to the first stored sector of the
        // next session.
        if (const auto next = next_session_start(layout, lba); next > lba) {
            lba = next;
            continue;
        }
        const bool in_track = layout.track_at(lba).has_value();
        u32 n = 1;
        while (n < kRun && lba + static_cast<s32>(n) < end &&
               layout.track_at(lba + static_cast<s32>(n)).has_value() == in_track) {
            ++n;
        }
        if (in_track) {
            if (auto r = image.read_raw(lba, n, raw); !r.ok()) {
                remove_parts();
                return r;
            }
        } else {
            std::fill(raw.begin(), raw.end(), u8{0});
        }
        if (auto r = image.read_subchannel(lba, n, subs); !r.ok()) {
            remove_parts();
            return r;
        }
        img.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(usize{n} * kRawSectorBytes));
        sub.write(reinterpret_cast<const char*>(subs.data()),
                  static_cast<std::streamsize>(usize{n} * kSubchannelBytes));
        if (!img || !sub) {
            remove_parts();
            return fail(ErrorCode::io, "Cannot write the CloneCD image files");
        }
        lba += static_cast<s32>(n);
        if (progress) {
            progress(static_cast<f64>(lba) / static_cast<f64>(end));
        }
    }
    img.close();
    sub.close();
    {
        std::ofstream text(temp(ccd), std::ios::binary | std::ios::trunc);
        text << format_ccd(layout);
        if (!text) {
            remove_parts();
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(ccd));
        }
    }
    std::error_code error;
    std::filesystem::rename(temp(img_path), img_path, error);
    if (!error) {
        std::filesystem::rename(temp(sub_path), sub_path, error);
    }
    if (!error) {
        std::filesystem::rename(temp(ccd), ccd, error);
    }
    if (error) {
        remove_parts();
        return fail(ErrorCode::io, "Cannot rename the CloneCD image files: " + error.message());
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

}  // namespace dc::fs

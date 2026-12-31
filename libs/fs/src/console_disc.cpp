// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/console_disc.hpp>

#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/xdvdfs.hpp>

#include "disc_text.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace dc::fs {

using detail::be24;
using detail::field_text;
using detail::le16;
using detail::le32;

namespace {

/// The bytes of one sector of user data.
constexpr usize kSector = kUserSectorBytes;
/// The sectors at the start of the data track that hold the headers of all systems.
constexpr u64 kHeadSectors = 2;
/// The sector of the ISO 9660 primary volume descriptor, from the start of the session.
constexpr u64 kDescriptorSector = 16;
/// The largest text or parameter file that the detectors read.
constexpr u64 kMaxSmallFile = 64U << 10U;

/// What the detectors examine: the first two sectors of the track, the text fields of the ISO 9660 descriptor, and the
/// open volume.
class DiscProbe {
public:
    /// Reads the sectors. A sector that cannot be read stays zeros.
    DiscProbe(BlockSource& source, u64 start, Volume* volume) : source_(source), start_(start), volume_(volume) {
        const u64 blocks = source.block_count();
        if (start < blocks) {
            const u64 count = std::min(kHeadSectors, blocks - start);
            (void)source.read(start, static_cast<u32>(count),
                              std::span<u8>(head_).first(static_cast<usize>(count) * kSector));
        }
        std::array<u8, kSector> descriptor{};
        if (start + kDescriptorSector < blocks && source.read(start + kDescriptorSector, 1, descriptor).ok() &&
            text_at(descriptor, 1, "CD001")) {
            system_id_ = field_text(std::span<const u8>(descriptor).subspan(8, 32));
            volume_id_ = field_text(std::span<const u8>(descriptor).subspan(40, 32));
        }
    }

    /// Gives the source of the disc.
    [[nodiscard]] BlockSource& source() const noexcept { return source_; }
    /// Gives the first sector of the data track.
    [[nodiscard]] u64 start() const noexcept { return start_; }
    /// Gives the system identifier of the ISO 9660 volume, or an empty text.
    [[nodiscard]] const std::string& system_id() const noexcept { return system_id_; }
    /// Gives the volume identifier of the ISO 9660 volume, or an empty text.
    [[nodiscard]] const std::string& volume_id() const noexcept { return volume_id_; }
    /// Gives the first two sectors of the track.
    [[nodiscard]] std::span<const u8> head() const noexcept { return head_; }

    /// Tells if the first sectors have a text at a byte.
    [[nodiscard]] bool has_text(usize at, std::string_view text) const noexcept { return text_at(head_, at, text); }
    /// Gives the text of a field of the first sectors.
    [[nodiscard]] std::string field(usize at, usize bytes) const { return field_text(head().subspan(at, bytes)); }

    /// Tells if the volume has a file or a folder.
    [[nodiscard]] bool has_path(std::string_view path) const { return volume_ != nullptr && volume_->find(path).ok(); }
    /// Reads a small file of the volume. It gives no bytes when the file is missing, too large or not readable.
    [[nodiscard]] std::vector<u8> small_file(std::string_view path) const {
        if (volume_ == nullptr) {
            return {};
        }
        const auto entry = volume_->find(path);
        if (!entry.ok() || entry.value().folder || entry.value().size > kMaxSmallFile) {
            return {};
        }
        std::vector<u8> out(static_cast<usize>(entry.value().size));
        const auto n = volume_->read(entry.value(), 0, out);
        out.resize(n.ok() ? n.value() : 0);
        return out;
    }

private:
    /// Tells if bytes have a text at a place.
    static bool text_at(std::span<const u8> bytes, usize at, std::string_view text) noexcept {
        return at + text.size() <= bytes.size() &&
               std::equal(text.begin(), text.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at),
                          [](char c, u8 b) { return static_cast<u8>(c) == b; });
    }

    BlockSource& source_;
    u64 start_;
    Volume* volume_;
    std::array<u8, kHeadSectors * kSector> head_{};
    std::string system_id_;
    std::string volume_id_;
};

/// Adds a part to a list of words: "Japan", then "Japan, USA".
void add_word(std::string& list, std::string_view word) {
    if (!list.empty()) {
        list += ", ";
    }
    list += word;
}

/// Gives the regions of a Sega header: the letters J, T, U, B, K, A, E and L. A header with other characters (the old
/// hexadecimal form) gives its text.
std::string sega_regions(const std::string& letters) {
    std::string out;
    for (const char c : letters) {
        switch (c) {
            case 'J': add_word(out, "Japan"); break;
            case 'T': add_word(out, "Asia"); break;
            case 'U': add_word(out, "USA"); break;
            case 'B': add_word(out, "Brazil"); break;
            case 'K': add_word(out, "Korea"); break;
            case 'A': add_word(out, "Asia (PAL)"); break;
            case 'E': add_word(out, "Europe"); break;
            case 'L': add_word(out, "Latin America"); break;
            case ' ': break;
            default: return letters;
        }
    }
    return out;
}

/// Gives the region of the country letter of a Nintendo game code.
std::string nintendo_region(char letter) {
    switch (letter) {
        case 'J': return "Japan";
        case 'E': return "USA";
        case 'P': return "Europe";
        case 'D': return "Germany";
        case 'F': return "France";
        case 'I': return "Italy";
        case 'S': return "Spain";
        case 'K': return "Korea";
        case 'R': return "Russia";
        case 'T': return "Taiwan";
        case 'U': return "Australia";
        default: return {};
    }
}

/// Gives the region of a Sony product code from its third letter, for example "SLUS" or "BLES".
std::string sony_region(std::string_view product) {
    if (product.size() < 4) {
        return {};
    }
    switch (product[2]) {
        case 'U': return "USA";
        case 'E': return "Europe";
        case 'P':
        case 'J': return "Japan";
        case 'K': return "Korea";
        case 'A': return "Asia";
        default: return {};
    }
}

/// Gives the value of a line "KEY = value" of a text file, or nothing.
std::optional<std::string> config_value(std::span<const u8> file, std::string_view key) {
    std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    while (!text.empty()) {
        const auto end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const auto equal = line.find('=');
        if (equal != std::string_view::npos && detail::same_name_ascii(detail::trim(line.substr(0, equal)), key)) {
            return std::string(detail::trim(line.substr(equal + 1)));
        }
    }
    return std::nullopt;
}

/// Gives the product code of a PlayStation program: "cdrom:\SLUS_005.94;1" gives "SLUS-00594". A name of another form
/// gives an empty text.
std::string product_of_program(std::string_view path) {
    if (const auto slash = path.find_last_of("\\/:"); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    path = path.substr(0, path.find(';'));
    std::string out;
    for (const char c : path) {
        if (c == '_' || c == '-') {
            out.push_back('-');
        } else if (c != '.') {
            out.push_back(detail::ascii_upper(c));
        }
    }
    /// Tells if a character is a digit.
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const bool code = out.size() >= 9 && out[4] == '-' && std::all_of(out.begin() + 5, out.end(), digit);
    return code ? out : std::string();
}

/// Gives a text value of a PARAM.SFO file (PSP and PlayStation 3), or an empty text. The file has a header, a table of
/// 16-byte entries, the keys and the data, all little-endian.
std::string sfo_text(std::span<const u8> file, std::string_view key) {
    constexpr usize kHeader = 20;
    constexpr usize kEntry = 16;
    if (file.size() < kHeader || file[0] != 0 || file[1] != 'P' || file[2] != 'S' || file[3] != 'F') {
        return {};
    }
    const u64 keys = le32(&file[8]);
    const u64 data = le32(&file[12]);
    const u64 count = le32(&file[16]);
    for (u64 i = 0; i < count && kHeader + (i + 1) * kEntry <= file.size(); ++i) {
        const u8* p = &file[static_cast<usize>(kHeader + i * kEntry)];
        const u64 key_at = keys + le16(p);
        const u64 value_at = data + le32(p + 12);
        const u64 bytes = le32(p + 4);
        if (key_at + key.size() >= file.size() || value_at > file.size() || bytes > file.size() - value_at) {
            continue;
        }
        const auto* name = reinterpret_cast<const char*>(&file[static_cast<usize>(key_at)]);
        if (std::string_view(name, key.size()) != key || name[key.size()] != '\0') {
            continue;
        }
        const std::string_view value(reinterpret_cast<const char*>(file.data()) + value_at, static_cast<usize>(bytes));
        return std::string(detail::trim(value.substr(0, value.find('\0'))));
    }
    return {};
}

/// Fills the facts of a PARAM.SFO file. A PSP file has DISC_ID and a PlayStation 3 file has TITLE_ID.
void apply_sfo(std::span<const u8> file, ConsoleDiscInfo& out) {
    out.title = sfo_text(file, "TITLE");
    out.product = sfo_text(file, "DISC_ID");
    if (out.product.empty()) {
        out.product = sfo_text(file, "TITLE_ID");
    }
    out.version = sfo_text(file, "DISC_VERSION");
    if (out.version.empty()) {
        out.version = sfo_text(file, "VERSION");
    }
    out.region = sony_region(out.product);
}

/// Finds a Mega-CD disc: the disc header at byte 0 and the header of a Mega Drive program at byte 100h.
bool detect_mega_cd(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_text(0, "SEGADISC") && !p.has_text(0, "SEGABOOTDISC") && !p.has_text(0, "SEGADATADISC")) {
        return false;
    }
    const std::string hardware = p.field(0x100, 16);
    out.system = hardware.find("32X") != std::string::npos ? ConsoleSystem::mega_cd_32x : ConsoleSystem::mega_cd;
    out.maker = p.field(0x110, 16);
    // The title for other countries, or else the title for Japan.
    out.title = p.field(0x150, 48);
    if (out.title.empty()) {
        out.title = p.field(0x120, 48);
    }
    out.product = p.field(0x180, 14);
    out.region = sega_regions(p.field(0x1F0, 3));
    return true;
}

/// The places of the fields of a Saturn or Dreamcast header, which have the same kind of layout.
struct SegaLayout {
    ConsoleSystem system;
    std::string_view hardware;
    usize product, product_bytes, version, version_bytes, date, region, region_bytes, title, title_bytes;
};

/// Fills the facts of a Saturn or Dreamcast header, or gives false when the hardware ID is another.
bool apply_sega(const DiscProbe& p, const SegaLayout& at, ConsoleDiscInfo& out) {
    if (!p.has_text(0, at.hardware)) {
        return false;
    }
    out.system = at.system;
    out.maker = p.field(0x10, 16);
    out.product = p.field(at.product, at.product_bytes);
    out.version = p.field(at.version, at.version_bytes);
    out.date = p.field(at.date, 8);
    out.region = sega_regions(p.field(at.region, at.region_bytes));
    out.title = p.field(at.title, at.title_bytes);
    return true;
}

/// Finds a Saturn disc.
bool detect_saturn(const DiscProbe& p, ConsoleDiscInfo& out) {
    return apply_sega(p, {ConsoleSystem::saturn, "SEGA SEGASATURN ", 0x20, 10, 0x2A, 6, 0x30, 0x40, 10, 0x60, 112},
                      out);
}

/// Finds a Dreamcast disc.
bool detect_dreamcast(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!apply_sega(p, {ConsoleSystem::dreamcast, "SEGA SEGAKATANA ", 0x40, 10, 0x4A, 6, 0x50, 0x30, 8, 0x80, 128},
                    out)) {
        return false;
    }
    out.boot_file = p.field(0x60, 16);
    return true;
}

/// Adds a program at a sector number from the start of the data track, when it is in the source.
void add_program(const DiscProbe& p, u64 sector, u64 sectors, ConsoleDiscInfo& out) {
    const u64 first = p.start() + sector;
    if (sectors > 0 && first + sectors <= p.source().block_count()) {
        out.programs.push_back({"Boot program.bin", static_cast<s32>(first), static_cast<u32>(sectors)});
    }
}

/// Finds a PC Engine disc from its boot sector, which is sector 1 of the data track: 32 bytes of start values, the
/// system name, the copyright and the program name.
bool detect_pc_engine(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_text(kSector + 0x20, "PC Engine CD-ROM SYSTEM")) {
        return false;
    }
    out.system = ConsoleSystem::pc_engine;
    out.title = p.field(kSector + 0x6A, 16);
    // The first sector of the program (3 bytes) and its number of sectors.
    add_program(p, be24(&p.head()[kSector]), p.head()[kSector + 3], out);
    return true;
}

/// Finds a PC-FX disc from sector 0 of the data track. Sector 1 has the title, the place of the program and the maker.
bool detect_pc_fx(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_text(0, "PC-FX:Hu_CD-ROM")) {
        return false;
    }
    out.system = ConsoleSystem::pc_fx;
    out.title = p.field(kSector, 32);
    add_program(p, le32(&p.head()[kSector + 0x20]), le32(&p.head()[kSector + 0x24]), out);
    out.maker = p.field(kSector + 0x34, 60);
    out.date = p.field(kSector + 0x78, 8);
    return true;
}

/// Finds a 3DO disc from the Opera volume label.
bool detect_three_do(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (p.start() != 0 || !has_opera(p.source())) {
        return false;
    }
    out.system = ConsoleSystem::three_do;
    out.boot_file = "LaunchMe";
    return true;
}

/// Finds a GameCube or Wii disc from its header.
bool detect_nintendo(const DiscProbe& p, ConsoleDiscInfo& out) {
    const auto header = p.start() == 0 ? read_nintendo_header(p.source()) : std::nullopt;
    if (!header) {
        return false;
    }
    out.system = header->kind == NintendoDiscKind::wii ? ConsoleSystem::wii : ConsoleSystem::gamecube;
    out.title = header->title;
    out.product = header->game_id;
    out.version = "1." + std::string(header->version < 10 ? "0" : "") + std::to_string(header->version);
    if (header->game_id.size() == 6) {
        out.region = nintendo_region(header->game_id[3]);
        out.maker = header->game_id.substr(4);
    }
    return true;
}

/// Finds a Wii U disc: the plain text of its first sector starts with the product code, for example "WUP-P-ARDE".
bool detect_wii_u(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (p.start() != 0 || !p.has_text(0, "WUP-")) {
        return false;
    }
    out.system = ConsoleSystem::wii_u;
    out.product = p.field(0, 10);
    out.region = out.product.size() == 10 ? nintendo_region(out.product[9]) : std::string();
    return true;
}

/// Finds an Xbox or Xbox 360 disc: an XDVDFS volume with the start program of the console.
bool detect_xbox(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (p.start() != 0 || !find_xdvdfs(p.source())) {
        return false;
    }
    auto volume = open_xdvdfs(p.source());
    if (!volume.ok()) {
        return false;
    }
    if (volume.value().find("/default.xex").ok()) {
        out.system = ConsoleSystem::xbox360;
        out.boot_file = "default.xex";
    } else {
        out.system = ConsoleSystem::xbox;
        out.boot_file = "default.xbe";
    }
    return true;
}

/// Finds an FM Towns disc from the start of its boot sector.
bool detect_fm_towns(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_text(0, "IPL4")) {
        return false;
    }
    out.system = ConsoleSystem::fm_towns;
    out.title = p.volume_id();
    return true;
}

/// Finds a PlayStation 3 disc from its PS3_DISC.SFB file.
bool detect_playstation3(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_path("/PS3_DISC.SFB")) {
        return false;
    }
    out.system = ConsoleSystem::playstation3;
    apply_sfo(p.small_file("/PS3_GAME/PARAM.SFO"), out);
    if (out.product.empty() && p.has_text(kSector, "PlayStation3")) {
        // Sector 1 has the product code, also on a disc that has no key here.
        out.product = p.field(kSector + 16, 32);
    }
    out.boot_file = "PS3_GAME/USRDIR/EBOOT.BIN";
    return true;
}

/// Finds a PSP disc from its UMD_DATA.BIN file.
bool detect_psp(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (!p.has_path("/UMD_DATA.BIN")) {
        return false;
    }
    out.system = ConsoleSystem::psp;
    apply_sfo(p.small_file("/PSP_GAME/PARAM.SFO"), out);
    if (out.product.empty()) {
        // The product code is the first field of UMD_DATA.BIN.
        const auto data = p.small_file("/UMD_DATA.BIN");
        const auto bar = std::find(data.begin(), data.end(), u8{'|'});
        out.product = field_text(std::span<const u8>(data).first(static_cast<usize>(bar - data.begin())));
        out.region = sony_region(out.product);
    }
    out.boot_file = "PSP_GAME/SYSDIR/EBOOT.BIN";
    return true;
}

/// Finds a PlayStation or PlayStation 2 disc from SYSTEM.CNF: BOOT2 is the program of a PlayStation 2. An old
/// PlayStation disc has no SYSTEM.CNF, and starts PSX.EXE.
bool detect_playstation(const DiscProbe& p, ConsoleDiscInfo& out) {
    const auto config = p.small_file("/SYSTEM.CNF");
    if (const auto boot2 = config_value(config, "BOOT2")) {
        out.system = ConsoleSystem::playstation2;
        out.boot_file = *boot2;
        out.version = config_value(config, "VER").value_or("");
    } else if (const auto boot = config_value(config, "BOOT")) {
        out.system = ConsoleSystem::playstation;
        out.boot_file = *boot;
    } else if (p.system_id() == "PLAYSTATION" && p.has_path("/PSX.EXE")) {
        out.system = ConsoleSystem::playstation;
        out.boot_file = "PSX.EXE";
    } else {
        return false;
    }
    out.product = product_of_program(out.boot_file);
    out.region = sony_region(out.product);
    return true;
}

/// A system that a file in the root folder identifies.
struct MarkerFile {
    std::string_view path;
    ConsoleSystem system;
};

/// The files that only the discs of one system have. CD32 is before CDTV, because a disc for both has both files.
constexpr std::array<MarkerFile, 4> kMarkerFiles{{
    {"/IPL.TXT", ConsoleSystem::neo_geo_cd},
    {"/CD32.TM", ConsoleSystem::amiga_cd32},
    {"/CDTV.TM", ConsoleSystem::cdtv},
    {"/CONTROL.TAT", ConsoleSystem::vis},
}};

/// Finds a Neo Geo CD, CD32, CDTV or VIS disc from a file in the root folder.
bool detect_marker_file(const DiscProbe& p, ConsoleDiscInfo& out) {
    for (const auto& marker : kMarkerFiles) {
        if (p.has_path(marker.path)) {
            out.system = marker.system;
            out.title = p.volume_id();
            return true;
        }
    }
    return false;
}

/// Finds a Playdia disc, or a CDTV disc without its trademark file, from the identifiers of the ISO 9660 volume.
bool detect_volume_id(const DiscProbe& p, ConsoleDiscInfo& out) {
    if (p.system_id() == "ASAHI-CDV" || p.volume_id() == "ASAHI-CDV") {
        out.system = ConsoleSystem::playdia;
        return true;
    }
    if (p.system_id() == "CDTV") {
        out.system = ConsoleSystem::cdtv;
        out.title = p.volume_id();
        return true;
    }
    return false;
}

/// A detector fills the facts and gives true for a disc of its system.
using Detector = bool (*)(const DiscProbe&, ConsoleDiscInfo&);

/// The detectors, in the order of their use: first the headers at a fixed place, then the files. Add a system here.
constexpr std::array kDetectors{
    Detector{detect_mega_cd},     Detector{detect_saturn},       Detector{detect_dreamcast},
    Detector{detect_pc_engine},   Detector{detect_pc_fx},        Detector{detect_three_do},
    Detector{detect_nintendo},    Detector{detect_wii_u},        Detector{detect_xbox},
    Detector{detect_fm_towns},    Detector{detect_playstation3}, Detector{detect_psp},
    Detector{detect_playstation}, Detector{detect_marker_file},  Detector{detect_volume_id},
};

/// The text in the header of a Jaguar CD program.
constexpr std::string_view kJaguarHeader = "ATARI APPROVED DATA HEADER ATRI";
/// The sectors at the start of a track that can hold the header.
constexpr u32 kJaguarSectors = 8;

/// Tells if raw audio bytes hold the Jaguar text. The two bytes of each sample can be in the other order, and the text
/// can start at each byte.
bool has_jaguar_header(std::vector<u8>& raw) {
    /// Searches the bytes in their present order.
    const auto found = [&raw] {
        return std::search(raw.begin(), raw.end(), kJaguarHeader.begin(), kJaguarHeader.end(),
                           [](u8 b, char c) { return b == static_cast<u8>(c); }) != raw.end();
    };
    if (found()) {
        return true;
    }
    for (usize i = 0; i + 1 < raw.size(); i += 2) {
        std::swap(raw[i], raw[i + 1]);
    }
    return found();
}

}  // namespace

/// The names of the systems.
const char* to_string(ConsoleSystem system) noexcept {
    switch (system) {
        case ConsoleSystem::unknown: return "";
        case ConsoleSystem::pc_engine: return "PC Engine CD / TurboGrafx-CD";
        case ConsoleSystem::cdtv: return "Commodore CDTV";
        case ConsoleSystem::amiga_cd32: return "Amiga CD32";
        case ConsoleSystem::mega_cd: return "Mega-CD / Sega CD";
        case ConsoleSystem::mega_cd_32x: return "Mega-CD 32X / Sega CD 32X";
        case ConsoleSystem::fm_towns: return "FM Towns";
        case ConsoleSystem::three_do: return "3DO";
        case ConsoleSystem::neo_geo_cd: return "Neo Geo CD";
        case ConsoleSystem::saturn: return "Sega Saturn";
        case ConsoleSystem::playstation: return "PlayStation";
        case ConsoleSystem::pc_fx: return "PC-FX";
        case ConsoleSystem::jaguar_cd: return "Atari Jaguar CD";
        case ConsoleSystem::dreamcast: return "Dreamcast";
        case ConsoleSystem::playstation2: return "PlayStation 2";
        case ConsoleSystem::gamecube: return "GameCube";
        case ConsoleSystem::psp: return "PlayStation Portable";
        case ConsoleSystem::xbox: return "Xbox";
        case ConsoleSystem::xbox360: return "Xbox 360";
        case ConsoleSystem::playstation3: return "PlayStation 3";
        case ConsoleSystem::wii: return "Wii";
        case ConsoleSystem::wii_u: return "Wii U";
        case ConsoleSystem::vis: return "Tandy / Memorex VIS";
        case ConsoleSystem::playdia: return "Bandai Playdia";
    }
    return "";
}

/// Asks each detector until one knows the disc.
ConsoleDiscInfo identify_console_disc(BlockSource& source, u64 start, Volume* volume) {
    if (source.block_size() != kSector) {
        return {};
    }
    const DiscProbe probe(source, start, volume);
    for (const Detector detect : kDetectors) {
        ConsoleDiscInfo info;
        if (detect(probe, info)) {
            return info;
        }
    }
    return {};
}

/// Searches the start of each track. An image with a data track is not a Jaguar disc.
ConsoleDiscInfo identify_audio_disc(DiscImage& image) {
    const auto& tracks = image.layout().tracks;
    if (std::any_of(tracks.begin(), tracks.end(), [](const ImageTrack& t) { return t.mode != TrackMode::audio; })) {
        return {};
    }
    std::vector<u8> raw;
    for (const auto& t : tracks) {
        const u32 count = std::min(kJaguarSectors, static_cast<u32>(t.end - t.start));
        raw.resize(usize{count} * kRawSectorBytes);
        if (image.read_raw(t.start, count, raw).ok() && has_jaguar_header(raw)) {
            ConsoleDiscInfo info;
            info.system = ConsoleSystem::jaguar_cd;
            return info;
        }
    }
    return {};
}

}  // namespace dc::fs

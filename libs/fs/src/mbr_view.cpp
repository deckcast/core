// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/mbr_view.hpp>

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/partition.hpp>

#include "le_bytes.hpp"
#include "report_text.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs {

namespace {

using detail::hex;
using detail::hex_bytes;
using detail::json_text;
using detail::le16;
using detail::le32;

/// The known boot code. tools/mbr_boot_code_hashes.py makes the rows from the published boot code of each system.
/// Windows rows compare the code without the messages (which change with the language); full_sha256 is the English
/// version of all 440 bytes. GRUB rows do not compare the BIOS parameter block and the place of the next stage.
/// The first row that agrees is the result, so a row that compares more bytes comes before a shorter one.
constexpr KnownBootCode kKnown[] = {
    {"Windows 7, 8, 10 and 11",
     BootCodeFamily::windows,
     355,
     {},
     "088995559ab317af9b3291408da689651e8353f62e0a478d92eb0b5a947063fd",
     "59019b8b59cffb325855cdc7716d38f8ce2112b9b027f2f8516992e2e686525b"},
    {"Windows Vista",
     BootCodeFamily::windows,
     354,
     {},
     "4799e8c92d32bca8e5103110a322523adb7a3909324132bd9abab8f3345e094a",
     "72e71a97245777b365065b0c8b132819bead8a79ab4084a76e878629b1ee08f7"},
    {"Windows 2000, XP and Server 2003",
     BootCodeFamily::windows,
     300,
     {},
     "b5ed343494f0326a08aa6abf7cc9aa4d96207532cf0d2b39453c6eb7bede19e3",
     "2b05e6b69b606894f940740ee299322c481dedf503107f4680e766202cbee212"},
    {"Windows 95 OSR2, 98 and ME",
     BootCodeFamily::windows,
     440,
     {BootCodeMask{0xDA, 0xE0}},
     "c7dfeba457c0ea804246f91f9636984259b0df5d0aa29f6cd861698b0a6791d0",
     ""},
    {"MS-DOS 3.3 to 6.22 and Windows 95",
     BootCodeFamily::dos,
     440,
     {},
     "8f29592f51a50162a9b4e959d64d3f052843dcef2e01eb33074184f7a14cfaec",
     ""},
    {"MS-DOS (FDISK /MBR variant F2)",
     BootCodeFamily::dos,
     440,
     {},
     "36645aa7246f89fbb5e50c3785e67a0df5d051bd75c43bdecd4338e5a7161da6",
     ""},
    {"GRUB 2 (boot.img 2.12)",
     BootCodeFamily::grub,
     440,
     {BootCodeMask{0x3, 0x5A}, BootCodeMask{0x5C, 0x68}},
     "bbc4730e1d859bd44ff8293a7029a9d682826150f354a78c60a2273c8cf5f2fb",
     ""},
    {"GRUB 2 (Rufus variant)",
     BootCodeFamily::grub,
     432,
     {BootCodeMask{0x3, 0x5A}, BootCodeMask{0x5C, 0x68}},
     "0029a4311ed29bfff4313006f479960dc7c7e22ca0d0d29e4baa00ae98cf6463",
     ""},
    {"GRUB 2 hybrid ISO (boot_hybrid.img 2.12)",
     BootCodeFamily::grub,
     432,
     {BootCodeMask{0x3, 0x5A}, BootCodeMask{0x5C, 0x68}},
     "da38f051f20cbda54cc6f59466a8e2954827c9eec257af28568a426440112d0a",
     ""},
    {"Grub4DOS", BootCodeFamily::grub, 423, {}, "8d42d0e28c1873a57b6327d09b32402e86407ea03349254f4c31093ed2b18670", ""},
    {"Syslinux 6 mbr.bin",
     BootCodeFamily::syslinux,
     440,
     {},
     "4746f74bc9b9d3d579c41988a4a29bb7ac932ad1c70470ea779ea161eb799b64",
     ""},
    {"Syslinux 6 mbr_c.bin",
     BootCodeFamily::syslinux,
     440,
     {},
     "66a1c4f8c67cff93326d4290a6991ff798fd304ac70c3e10cb192473cf5560f3",
     ""},
    {"Syslinux 6 mbr_f.bin",
     BootCodeFamily::syslinux,
     440,
     {},
     "045aa462391c89e05375d7c45f3052fe3ab0472b5b97100e04fc1812621985e2",
     ""},
    {"Syslinux 6 gptmbr.bin (hybrid GPT)",
     BootCodeFamily::syslinux,
     440,
     {},
     "d2a9081727f91f4c38494e52cdeb86ebd9009fead17a739effbad4011c581d1f",
     ""},
    {"Syslinux 6 gptmbr_c.bin",
     BootCodeFamily::syslinux,
     440,
     {},
     "943d35354cbeb127e2f03725f30165926f99b7b49e14c48d7ca4c3753b2f36f1",
     ""},
    {"Syslinux 6 gptmbr_f.bin",
     BootCodeFamily::syslinux,
     440,
     {},
     "4181e5a3457df6c7a973b1e10784518a29563097aee967f2481583afec5b3b73",
     ""},
    {"Syslinux 6 altmbr.bin",
     BootCodeFamily::syslinux,
     439,
     {},
     "2bdbb935ac1c41dd9f2a8a96f2adac34540833df148bc32b8e06f0ddb137acc7",
     ""},
    {"Syslinux 6 altmbr_c.bin",
     BootCodeFamily::syslinux,
     439,
     {},
     "3e9ac2e0ad2d35b15fea3346d5e783653b91df0e88656176be9185eb3fb09ad5",
     ""},
    {"Syslinux 6 altmbr_f.bin",
     BootCodeFamily::syslinux,
     439,
     {},
     "900518d6323dc8a66f4400e598e7c1cfa90f2bb8482e07d237e0831b8888f86d",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdpfx.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "7b43a4dd2061e95da55af51d57a2385c257d64444ee2a62264bcf634a1d0945b",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdppx.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "11f69db5a8aedf44395f4d1f30c1044436edf1831a725259e1acb7323dc0a8d2",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdpfx_c.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "849a8b725994ed1313ba6f3f02dce86d9acb0e6b0541c31aa7afc755db7a2be4",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdpfx_f.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "da6ae2ad52205b603cfcec6d3afeed2fd03e0cb444ddbe0a7dfec6490651c89b",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdppx_c.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "aedfd2381d03c46c091ce178c1bbd9e6cea0ca51e1f281b7e4172612a0159a88",
     ""},
    {"ISOLINUX 6 hybrid ISO (isohdppx_f.bin)",
     BootCodeFamily::syslinux,
     432,
     {},
     "918b8a1f66f868375aefd9990f852582306f51459df5046df295814502b79d5b",
     ""},
    {"ReactOS", BootCodeFamily::other, 267, {}, "5f0a786ea138aad7a7a43bd62abc789a705235baadef02bb5370bb2d13101807", ""},
    {"KolibriOS",
     BootCodeFamily::other,
     440,
     {},
     "47d10a4df34054f5e0d8deadf14e39310410540396f7bd1aaef79229e57d2408",
     ""},
    {"Rufus", BootCodeFamily::other, 440, {}, "4fca7dcfac9f90390d00ab42c2e814952fbce41c83aa87c5c696e663efd60259", ""},
    {"Rufus (with message)",
     BootCodeFamily::other,
     440,
     {},
     "fcf95de35a7b006caf1dd16492c83b36539037b16ef21864fc2a7e9509ba053c",
     ""},
};

/// Gives boot code as 440 bytes: fewer bytes get zeros after them.
std::array<u8, kMbrCodeBytes> code_area(std::span<const u8> code) noexcept {
    std::array<u8, kMbrCodeBytes> a{};
    std::copy_n(code.begin(), std::min(code.size(), a.size()), a.begin());
    return a;
}

/// Tells if a code area is a DeckCast boot code followed by zeros.
bool same_code(const std::array<u8, kMbrCodeBytes>& area, std::span<const u8> code) noexcept {
    return code.size() <= area.size() && std::equal(code.begin(), code.end(), area.begin()) &&
           std::all_of(area.begin() + static_cast<std::ptrdiff_t>(code.size()), area.end(),
                       [](u8 b) { return b == 0; });
}

/// Gives the SHA-256 text of the compared bytes of a row. Rows that compare the same bytes share one digest.
class RowDigests {
public:
    /// Keeps the code area.
    explicit RowDigests(const std::array<u8, kMbrCodeBytes>& area) noexcept : area_(area) {}

    /// Gives the lower case SHA-256 text of the bytes that a row compares.
    const std::string& of(const KnownBootCode& row) {
        for (const auto& c : cache_) {
            if (c.bytes == row.bytes && same_masks(c.masks, row.masks)) {
                return c.digest;
            }
        }
        auto bytes = area_;
        for (const auto& m : row.masks) {
            std::fill(bytes.begin() + m.first, bytes.begin() + std::min<usize>(m.end, row.bytes), u8{0});
        }
        Sha256 sha;
        sha.update(std::span<const u8>(bytes.data(), row.bytes));
        const auto d = sha.finish();
        cache_.push_back({row.bytes, row.masks, to_hex(d)});
        return cache_.back().digest;
    }

private:
    /// One digest that was made.
    struct Entry {
        u16 bytes{0};
        std::array<BootCodeMask, 2> masks{};
        std::string digest;
    };

    /// Tells if two sets of masks are the same.
    static bool same_masks(const std::array<BootCodeMask, 2>& a, const std::array<BootCodeMask, 2>& b) noexcept {
        return std::equal(a.begin(), a.end(), b.begin(), [](const BootCodeMask& x, const BootCodeMask& y) {
            return x.first == y.first && x.end == y.end;
        });
    }

    const std::array<u8, kMbrCodeBytes>& area_;
    std::vector<Entry> cache_;
};

/// Tells if the code area has text.
bool has_text(const std::array<u8, kMbrCodeBytes>& area, std::string_view text) noexcept {
    const auto* begin = reinterpret_cast<const char*>(area.data());
    return std::string_view(begin, area.size()).find(text) != std::string_view::npos;
}

/// Gives a family from the messages in boot code that the table does not know.
BootCodeIdentity from_text(const std::array<u8, kMbrCodeBytes>& area) {
    BootCodeIdentity id;
    id.name = "Unknown";
    id.family = BootCodeFamily::unknown;
    id.match = BootCodeMatch::text;
    if (has_text(area, "GRUB") && (has_text(area, "Geom") || has_text(area, "Hard Disk"))) {
        id.name = "GRUB (version not in the table)";
        id.family = BootCodeFamily::grub;
    } else if (has_text(area, "ISOLINUX") || has_text(area, "isolinux") || has_text(area, "SYSLINUX")) {
        id.name = "Syslinux (version not in the table)";
        id.family = BootCodeFamily::syslinux;
    } else if (has_text(area, "Invalid partition table") || has_text(area, "Error loading operating system")) {
        id.name = "Microsoft-style boot code (version or language not in the table)";
        id.family = BootCodeFamily::windows;
    } else if (has_text(area, "LILO")) {
        id.name = "LILO";
        id.family = BootCodeFamily::other;
    } else {
        id.match = BootCodeMatch::none;
    }
    return id;
}

/// Tells if CHS bytes agree with an LBA for 255 heads and 63 sectors. After the CHS limit, FEh FFh FFh and FFh FFh
/// FFh agree.
bool chs_agrees(const std::array<u8, 3>& chs, u64 lba) noexcept {
    constexpr u64 kHeads = 255;
    constexpr u64 kSectors = 63;
    if (lba >= 1024 * kHeads * kSectors) {
        return chs[1] == 0xFF && chs[2] == 0xFF && chs[0] >= 0xFE;
    }
    const u64 c = lba / (kHeads * kSectors);
    const std::array<u8, 3> expected{static_cast<u8>((lba / kSectors) % kHeads),
                                     static_cast<u8>((lba % kSectors + 1) | ((c >> 2U) & 0xC0U)),
                                     static_cast<u8>(c & 0xFFU)};
    return chs == expected;
}

/// Reads one 16-byte entry of a record.
MbrEntryFacts entry_facts(const u8* e, u8 slot, u64 base) {
    MbrEntryFacts m;
    m.slot = slot;
    m.status = e[0];
    m.type = e[4];
    std::copy_n(e + 1, 3, m.chs_first.begin());
    std::copy_n(e + 5, 3, m.chs_last.begin());
    m.first_lba = le32(e + 8);
    m.sectors = le32(e + 12);
    m.chs_agrees = chs_agrees(m.chs_first, base + m.first_lba) &&
                   chs_agrees(m.chs_last, base + m.first_lba + (m.sectors == 0 ? 0 : m.sectors - 1));
    return m;
}

/// Gives CHS bytes as cylinder/head/sector text.
std::string chs_text(const std::array<u8, 3>& chs) {
    const unsigned cylinder = ((chs[1] & 0xC0U) << 2U) | chs[2];
    return std::to_string(cylinder) + "/" + std::to_string(chs[0]) + "/" + std::to_string(chs[1] & 0x3FU);
}

/// Gives CHS bytes as a JSON object.
std::string chs_json(const std::array<u8, 3>& chs) {
    const unsigned cylinder = ((chs[1] & 0xC0U) << 2U) | chs[2];
    return "{\"bytes\":\"" + hex_bytes(chs) + "\",\"cylinder\":" + std::to_string(cylinder) +
           ",\"head\":" + std::to_string(chs[0]) + ",\"sector\":" + std::to_string(chs[1] & 0x3FU) + "}";
}

/// Pads text with spaces to a width.
std::string pad(std::string text, usize width) {
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

}  // namespace

/// Gives the name of a family.
const char* to_string(BootCodeFamily family) noexcept {
    switch (family) {
        case BootCodeFamily::none: return "none";
        case BootCodeFamily::deckcast: return "deckcast";
        case BootCodeFamily::windows: return "windows";
        case BootCodeFamily::dos: return "dos";
        case BootCodeFamily::grub: return "grub";
        case BootCodeFamily::syslinux: return "syslinux";
        case BootCodeFamily::other: return "other";
        case BootCodeFamily::unknown: return "unknown";
    }
    return "unknown";
}

/// Gives the name of a match.
const char* to_string(BootCodeMatch match) noexcept {
    switch (match) {
        case BootCodeMatch::exact: return "exact";
        case BootCodeMatch::code_only: return "code_only";
        case BootCodeMatch::text: return "text";
        case BootCodeMatch::none: return "none";
    }
    return "none";
}

/// Gives the table of known boot code.
std::span<const KnownBootCode> known_boot_codes() noexcept {
    return kKnown;
}

/// Finds boot code in the table: DeckCast code first, then the rows in order, then the text.
BootCodeIdentity identify_boot_code(std::span<const u8> code) {
    const auto area = code_area(code);
    BootCodeIdentity id;
    if (std::all_of(area.begin(), area.end(), [](u8 b) { return b == 0; })) {
        return id;
    }
    id.match = BootCodeMatch::exact;
    id.compared_bytes = static_cast<u16>(kMbrCodeBytes);
    if (same_code(area, bios_mbr_code())) {
        id.name = "DeckCast BIOS boot code";
        id.family = BootCodeFamily::deckcast;
        return id;
    }
    if (same_code(area, no_bios_boot_code())) {
        id.name = "DeckCast no-boot code (INT 18h)";
        id.family = BootCodeFamily::deckcast;
        return id;
    }
    RowDigests digests(area);
    for (const auto& row : kKnown) {
        if (digests.of(row) != row.sha256) {
            continue;
        }
        id.name = std::string(row.name);
        id.family = row.family;
        id.compared_bytes = row.bytes;
        if (!row.full_sha256.empty()) {
            const KnownBootCode full{row.name, row.family, static_cast<u16>(kMbrCodeBytes), {}, row.full_sha256, {}};
            if (digests.of(full) == row.full_sha256) {
                id.compared_bytes = full.bytes;
            } else {
                id.match = BootCodeMatch::code_only;
            }
        }
        return id;
    }
    return from_text(area);
}

/// Finds the runs of at least four printable ASCII bytes.
std::vector<BootCodeText> boot_code_text(std::span<const u8> code) {
    std::vector<BootCodeText> out;
    usize start = 0;
    const auto flush = [&](usize end) {
        if (end - start >= 4) {
            out.push_back({static_cast<u16>(start),
                           std::string(reinterpret_cast<const char*>(code.data()) + start, end - start)});
        }
    };
    for (usize i = 0; i < code.size(); ++i) {
        if (code[i] < 0x20 || code[i] > 0x7E) {
            flush(i);
            start = i + 1;
        }
    }
    flush(code.size());
    return out;
}

/// Reads the facts of a record; an MBR also gets its boot code facts.
MbrFacts read_mbr_facts(std::span<const u8> s, u64 lba, bool master) {
    MbrFacts f;
    f.lba = lba;
    if (s.size() < 512) {
        return f;
    }
    f.signature = s[510] == 0x55 && s[511] == 0xAA;
    if (master) {
        f.disk_signature = le32(&s[440]);
        f.reserved = le16(&s[444]);
        const auto code = s.first(kMbrCodeBytes);
        f.boot_code = std::any_of(code.begin(), code.end(), [](u8 b) { return b != 0; });
        Sha256 sha;
        sha.update(code);
        f.boot_code_sha256 = sha.finish();
        if (f.boot_code) {
            f.boot_code_name = identify_boot_code(code).name;
        }
    }
    for (u8 i = 0; i < 4; ++i) {
        const u8* e = &s[446 + 16 * usize{i}];
        if (e[4] != 0) {
            f.entries.push_back(entry_facts(e, i, master ? 0 : lba));
        }
    }
    return f;
}

/// Makes the view of one sector.
MbrView view_mbr(std::span<const u8> sector) {
    MbrView v;
    std::copy_n(sector.begin(), std::min(sector.size(), v.sector.size()), v.sector.begin());
    const std::span<const u8> s(v.sector);
    v.facts = read_mbr_facts(s, 0, true);
    for (u8 i = 0; i < 4; ++i) {
        v.slots[i] = entry_facts(&s[446 + 16 * usize{i}], i, 0);
    }
    const auto code = s.first(kMbrCodeBytes);
    v.boot_code = identify_boot_code(code);
    v.facts.boot_code_name = v.facts.boot_code ? v.boot_code.name : std::string();
    v.text = boot_code_text(code);
    Sha256 sha;
    sha.update(s);
    v.sector_sha256 = sha.finish();
    Sha1 sha1;
    sha1.update(code);
    v.boot_code_sha1 = sha1.finish();
    return v;
}

/// Reads the first sector and makes the view.
Result<MbrView> read_mbr_view(BlockSource& disk) {
    std::array<u8, 512> sector{};
    if (disk.block_count() * disk.block_size() < sector.size()) {
        return Error{ErrorCode::invalid_argument, "The disk is smaller than one sector"};
    }
    if (auto r = disk.read_bytes(0, sector); !r.ok()) {
        return r.error();
    }
    return view_mbr(sector);
}

/// Writes 16 bytes on each line: the offset, the bytes and the printable ASCII.
std::string hex_dump(std::span<const u8> bytes, u64 first_offset) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve((bytes.size() + 15) / 16 * 76);
    for (usize row = 0; row < bytes.size(); row += 16) {
        out += hex(first_offset + row, 4);
        out += "  ";
        std::string ascii;
        for (usize i = row; i < row + 16; ++i) {
            if (i < bytes.size()) {
                out += kDigits[bytes[i] >> 4U];
                out += kDigits[bytes[i] & 0x0FU];
                ascii += bytes[i] >= 0x20 && bytes[i] <= 0x7E ? static_cast<char>(bytes[i]) : '.';
            } else {
                out += "  ";
            }
            out += i == row + 7 ? "  " : " ";
        }
        out += "|" + ascii + "|\n";
    }
    return out;
}

/// Writes the view for a person.
std::string mbr_view_text(const MbrView& v) {
    std::string out;
    const auto line = [&](const std::string& text) { out += text + "\n"; };
    const auto& f = v.facts;
    line("Boot signature (bytes 510-511): " + hex(v.sector[510], 2) + " " + hex(v.sector[511], 2) +
         (f.signature ? " (valid)" : " (not 55 AA: the disk has no MBR)"));
    line("Disk signature (bytes 440-443): " + hex(f.disk_signature, 8));
    line("Bytes 444-445: " + hex(f.reserved, 4) + (f.reserved == 0x5A5A ? " (copy-protected)" : ""));
    std::string match;
    switch (v.boot_code.match) {
        case BootCodeMatch::exact: match = " (exact, " + std::to_string(v.boot_code.compared_bytes) + " bytes)"; break;
        case BootCodeMatch::code_only:
            match = " (the code agrees; the messages are in another language or changed)";
            break;
        case BootCodeMatch::text: match = " (from the text in it, not from a checksum)"; break;
        case BootCodeMatch::none: break;
    }
    line("Boot code: " + (f.boot_code ? v.boot_code.name + match : std::string("empty (all zeros)")));
    line("Boot code SHA-256: " + to_hex(f.boot_code_sha256));
    line("Boot code SHA-1: " + to_hex(v.boot_code_sha1));
    line("Sector SHA-256: " + to_hex(v.sector_sha256));
    line("");
    line("#  Status  Type                          CHS first     CHS last      First LBA   Sectors     CHS");
    for (const auto& e : v.slots) {
        if (e.type == 0 && e.first_lba == 0 && e.sectors == 0) {
            line(std::to_string(e.slot + 1) + "  (empty)");
            continue;
        }
        line(std::to_string(e.slot + 1) + "  " + pad(hex(e.status, 2) + "h" + (e.status == 0x80 ? "*" : ""), 8) +
             pad(hex(e.type, 2) + "h " + mbr_type_text(e.type), 30) + pad(chs_text(e.chs_first), 14) +
             pad(chs_text(e.chs_last), 14) + pad(std::to_string(e.first_lba), 12) + pad(std::to_string(e.sectors), 12) +
             (e.chs_agrees ? "agrees" : "differs"));
    }
    if (!v.text.empty()) {
        line("");
        line("Text in the boot code:");
        for (const auto& t : v.text) {
            line("  " + hex(t.offset, 4) + "  " + t.text);
        }
    }
    line("");
    out += hex_dump(v.sector);
    return out;
}

/// Writes the view as JSON.
std::string mbr_view_json(const MbrView& v) {
    const auto& f = v.facts;
    std::string out = "{\"boot_signature\":" + std::string(f.signature ? "true" : "false") + ",\"disk_signature\":\"" +
                      hex(f.disk_signature, 8) + "\",\"reserved\":\"" + hex(f.reserved, 4) +
                      "\",\"boot_code\":{\"present\":" + (f.boot_code ? "true" : "false") +
                      ",\"name\":" + json_text(v.boot_code.name) + ",\"family\":\"" + to_string(v.boot_code.family) +
                      "\",\"match\":\"" + to_string(v.boot_code.match) +
                      "\",\"compared_bytes\":" + std::to_string(v.boot_code.compared_bytes) + ",\"sha256\":\"" +
                      to_hex(f.boot_code_sha256) + "\",\"sha1\":\"" + to_hex(v.boot_code_sha1) +
                      "\"},\"sector_sha256\":\"" + to_hex(v.sector_sha256) + "\",\"entries\":[";
    for (const auto& e : v.slots) {
        out += (e.slot == 0 ? "" : ",") + std::string("{\"slot\":") + std::to_string(e.slot) + ",\"status\":\"" +
               hex(e.status, 2) + "\",\"type\":\"" + hex(e.type, 2) +
               "\",\"type_name\":" + json_text(e.type == 0 ? std::string("Empty") : mbr_type_text(e.type)) +
               ",\"chs_first\":" + chs_json(e.chs_first) + ",\"chs_last\":" + chs_json(e.chs_last) +
               ",\"first_lba\":" + std::to_string(e.first_lba) + ",\"sectors\":" + std::to_string(e.sectors) +
               ",\"chs_agrees\":" + (e.chs_agrees ? "true" : "false") + "}";
    }
    out += "],\"text\":[";
    for (usize i = 0; i < v.text.size(); ++i) {
        out += (i == 0 ? "" : ",") + std::string("{\"offset\":") + std::to_string(v.text[i].offset) +
               ",\"text\":" + json_text(v.text[i].text) + "}";
    }
    return out + "],\"sector\":\"" + hex_bytes(v.sector) + "\"}";
}

}  // namespace dc::fs

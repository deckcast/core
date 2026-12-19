// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The MBR viewer: all fields of the first sector of a disk, a hexadecimal dump, the text in the boot code, and the
/// name of the boot code from a table of known checksums. identify_boot_code() compares the SHA-256 of the boot code
/// with the known boot code of Windows, MS-DOS, GRUB, Syslinux, ReactOS, KolibriOS, Rufus and DeckCast. Windows
/// keeps its messages after the code, in the language of the system, so the table compares the code part and the
/// full 440 bytes separately. GRUB writes the place of its next stage into its boot code, so the table does not
/// compare those bytes. Boot code that the table does not know gets a family from the text in it.

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition_report.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of boot code at the start of an MBR, before the disk signature.
inline constexpr usize kMbrCodeBytes = 440;

/// The family of a boot code.
enum class BootCodeFamily : u8 {
    none,      ///< The boot code area is all zeros.
    deckcast,  ///< The boot code that DeckCast writes.
    windows,   ///< Windows NT, 2000 and later, or Windows 95, 98 and ME.
    dos,       ///< MS-DOS and the first Windows 95.
    grub,      ///< GRUB 2 or Grub4DOS.
    syslinux,  ///< Syslinux.
    other,     ///< A known boot code of another system, for example ReactOS or Rufus.
    unknown,   ///< A boot code that the table does not know.
};

/// Gives the name of a family, for example "windows".
[[nodiscard]] const char* to_string(BootCodeFamily family) noexcept;

/// How well boot code agrees with the table.
enum class BootCodeMatch : u8 {
    exact,      ///< All compared bytes agree.
    code_only,  ///< The code agrees, the messages after it do not (for example Windows in another language).
    text,       ///< The table does not know it; the text in it tells the family.
    none,       ///< The table does not know it and the text tells nothing, or the area is all zeros.
};

/// Gives the name of a match, for example "exact".
[[nodiscard]] const char* to_string(BootCodeMatch match) noexcept;

/// A range of bytes of boot code that the comparison does not use, because a tool writes values there.
struct BootCodeMask {
    u16 first{0};  ///< The first byte.
    u16 end{0};    ///< The byte after the last.
};

/// One row of the table of known boot code.
struct KnownBootCode {
    std::string_view name;                         ///< The name, for example "Windows 7, 8, 10 and 11".
    BootCodeFamily family{BootCodeFamily::other};  ///< The family.
    u16 bytes{0};                                  ///< The bytes from the start that the comparison uses.
    std::array<BootCodeMask, 2> masks{};           ///< The ranges that the comparison sets to zero first.
    std::string_view sha256;                       ///< The SHA-256 of the compared bytes, in lower case hexadecimal.
    std::string_view full_sha256;                  ///< The SHA-256 of all 440 bytes of the English version, or empty.
};

/// Gives the table of known boot code.
[[nodiscard]] std::span<const KnownBootCode> known_boot_codes() noexcept;

/// The boot code that identify_boot_code() found.
struct BootCodeIdentity {
    std::string name{"None"};                     ///< The name, or "None", or "Unknown".
    BootCodeFamily family{BootCodeFamily::none};  ///< The family.
    BootCodeMatch match{BootCodeMatch::none};     ///< How well it agrees.
    u16 compared_bytes{0};                        ///< The bytes that the comparison used.
};

/// Finds the boot code of the first 440 bytes of an MBR in the table of known boot code. Fewer bytes are filled with
/// zeros; more bytes are not used.
[[nodiscard]] BootCodeIdentity identify_boot_code(std::span<const u8> code);

/// Gives the text in boot code: each run of at least four printable ASCII bytes, with its offset.
struct BootCodeText {
    u16 offset{0};     ///< The offset of the first byte.
    std::string text;  ///< The text.
};

/// Finds the runs of at least four printable ASCII bytes in boot code.
[[nodiscard]] std::vector<BootCodeText> boot_code_text(std::span<const u8> code);

/// Reads the facts of an MBR (master is true) or of an extended boot record from its 512 bytes. lba is the sector of
/// the record. The facts have only the entries that have a type.
[[nodiscard]] MbrFacts read_mbr_facts(std::span<const u8> sector, u64 lba, bool master);

/// All that the MBR viewer shows of the first sector of a disk.
struct MbrView {
    std::array<u8, 512> sector{};          ///< The bytes of the sector.
    MbrFacts facts;                        ///< The fields of the sector.
    std::array<MbrEntryFacts, 4> slots{};  ///< All four entries, also the empty ones.
    BootCodeIdentity boot_code;            ///< The name of the boot code.
    std::vector<BootCodeText> text;        ///< The text in the boot code.
    Sha256Digest sector_sha256{};          ///< The SHA-256 of all 512 bytes.
    Sha1Digest boot_code_sha1{};           ///< The SHA-1 of the 440 bytes of boot code.
};

/// Makes the view of the 512 bytes of an MBR. Fewer bytes are filled with zeros.
[[nodiscard]] MbrView view_mbr(std::span<const u8> sector);

/// Reads the first 512 bytes of a disk and makes the view.
[[nodiscard]] Result<MbrView> read_mbr_view(BlockSource& disk);

/// Gives a dump of bytes: 16 bytes on each line, with the offset, hexadecimal and the printable ASCII.
[[nodiscard]] std::string hex_dump(std::span<const u8> bytes, u64 first_offset = 0);

/// Writes the view for a person: the fields, the four entries, the boot code and its checksums, the text in it and
/// the dump.
[[nodiscard]] std::string mbr_view_text(const MbrView& view);

/// Writes the view as one JSON object.
[[nodiscard]] std::string mbr_view_json(const MbrView& view);

}  // namespace dc::fs

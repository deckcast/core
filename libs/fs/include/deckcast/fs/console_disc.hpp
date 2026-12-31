// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Finds the game console or the player that a disc is for, and reads the title, the product number and the other facts
/// that the disc has in its boot sectors or its files. It reads only headers and small files.
///
/// Most of these discs have an ISO 9660 volume, which the readers of dc_fs open as each other volume. The discs of the
/// PC Engine, the PC-FX and the Jaguar have no file system: their program finds its data by the sector number. For
/// those, ConsoleDiscInfo::programs gives the places of the boot program, and TrackVolume (track_volume.hpp) shows the
/// tracks as files.
///
/// Discs for the LaserActive have the headers of a Mega-CD or a PC Engine disc, so they have the names of those
/// systems. FM Towns and FM Towns Marty discs are the same.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/volume.hpp>

#include <string>
#include <vector>

namespace dc::fs {

/// The game consoles and players whose discs identify_console_disc() knows.
enum class ConsoleSystem : u8 {
    unknown,       ///< Not a disc of a known console.
    pc_engine,     ///< PC Engine CD-ROM2 or TurboGrafx-CD, also LaserActive LD-ROM2.
    cdtv,          ///< Commodore CDTV.
    amiga_cd32,    ///< Amiga CD32.
    mega_cd,       ///< Mega-CD or Sega CD, also LaserActive Mega LD.
    mega_cd_32x,   ///< Mega-CD 32X or Sega CD 32X.
    fm_towns,      ///< FM Towns or FM Towns Marty.
    three_do,      ///< 3DO.
    neo_geo_cd,    ///< Neo Geo CD.
    saturn,        ///< Sega Saturn.
    playstation,   ///< PlayStation.
    pc_fx,         ///< PC-FX.
    jaguar_cd,     ///< Atari Jaguar CD.
    dreamcast,     ///< Dreamcast (GD-ROM or CD).
    playstation2,  ///< PlayStation 2 (CD or DVD).
    gamecube,      ///< GameCube.
    psp,           ///< PlayStation Portable (UMD).
    xbox,          ///< Xbox.
    xbox360,       ///< Xbox 360.
    playstation3,  ///< PlayStation 3.
    wii,           ///< Wii.
    wii_u,         ///< Wii U.
    vis,           ///< Tandy or Memorex Video Information System.
    playdia,       ///< Bandai Playdia.
};

/// Gives the name of a system, for example "PC Engine CD / TurboGrafx-CD". Unknown gives an empty text.
[[nodiscard]] const char* to_string(ConsoleSystem system) noexcept;

/// A program that a disc without a file system names in its boot sector.
struct ConsoleProgram {
    std::string name;  ///< A file name for the program, for example "Boot program.bin".
    s32 lba{0};        ///< The first sector on the disc.
    u32 sectors{0};    ///< The number of sectors.
};

/// What the headers of a disc tell. A field is empty when the disc does not have it.
struct ConsoleDiscInfo {
    ConsoleSystem system{ConsoleSystem::unknown};  ///< The console.
    std::string title;                             ///< The title of the game.
    std::string product;                           ///< The product number, for example "SLUS-00594".
    std::string version;                           ///< The version of the disc.
    std::string region;     ///< The regions of the disc as words ("Japan, USA") or as the letters of the header.
    std::string maker;      ///< The company, or its code.
    std::string date;       ///< The release date as the header has it, for example "19990909".
    std::string boot_file;  ///< The program that the console starts.
    std::vector<ConsoleProgram> programs;  ///< The programs of a disc without a file system.

    /// Tells if the disc is for a known console.
    [[nodiscard]] bool known() const noexcept { return system != ConsoleSystem::unknown; }
    /// Tells if the discs of the system have no file system, so that only their tracks can show.
    [[nodiscard]] bool tracks_only() const noexcept {
        return system == ConsoleSystem::pc_engine || system == ConsoleSystem::pc_fx ||
               system == ConsoleSystem::jaguar_cd;
    }
};

/// Finds the console of a disc from its data track. It gives ConsoleSystem::unknown when no header agrees and when a
/// read fails.
/// @param source The user data of the disc in blocks of 2048 bytes, where block N is sector (LBA) N.
/// @param start The first sector of the data track of the session.
/// @param volume The open file system of the session, or nullptr when there is none.
[[nodiscard]] ConsoleDiscInfo identify_console_disc(BlockSource& source, u64 start, Volume* volume);

/// Finds an Atari Jaguar CD, which has only audio tracks: the program is in audio sectors after a text header. Give an
/// image without data tracks. Another image gives ConsoleSystem::unknown.
[[nodiscard]] ConsoleDiscInfo identify_audio_disc(DiscImage& image);

}  // namespace dc::fs

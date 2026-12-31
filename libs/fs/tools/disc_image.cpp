// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_disc_image: shows the layout of a disc image, or writes it as another container. CI uses it to give images to
// other programs, which check them as black boxes.
//
// Usage: dc_disc_image info IMAGE
//        dc_disc_image tracks IMAGE
//        dc_disc_image convert IMAGE OUTPUT
//        dc_disc_image files IMAGE
// "tracks" writes one line for each track: the number, the mode, the start (index 1), the end and the FNV-1a 64-bit
// hash of the user data (2048 bytes of each data sector, 2352 bytes of each audio sector) from the start to the end.
// The extension of OUTPUT selects the container: .ccd (CloneCD), .mds (Alcohol 120%), .nrg (Nero), .cdi (DiscJuggler),
// .dmg (Apple disk image, zlib), .dmgraw (Apple disk image without compression, written as OUTPUT with .dmg), or .iso,
// .toast and .cdr (the user data of the first data track).
// "files" writes one line for each entry of the ISO 9660 file system on the first data track (with Rock Ridge or
// Joliet names when the volume has them): the path, the type (d folder, l symbolic link, f file), and the size and
// the FNV-1a 64-bit hash of a file or the target of a link. The fields are separated by tab characters.
// "game-files" writes the same lines for the 3DO Opera, Xbox XDVDFS or GameCube file system of the first data track,
// and a first line with "3DO", "XDVDFS" or "GameCube" and the label or the title. With KEYFILE after IMAGE, it writes
// the files of a Wii, Wii U or PlayStation 3 disc that the keys of the file open. "hfs-files" writes the same lines for
// the HFS volume of the first data track (the data fork of each file). "fat-files" writes the same lines for the FAT12,
// FAT16 or FAT32 volume of a volume image file (not a disc image container), and a first line with the FAT type and the
// label. "exfat-files" writes the same lines for the exFAT volume of a volume image file, and a first line with "exFAT"
// and the label. "ntfs-files" writes the same lines for the NTFS volume of a volume image file, and a first line with
// "NTFS", the version and the label. "archive-files" writes the same lines for the files of an archive (archive.hpp),
// and a first line with the format and the filters. Files are read in parts of 64 KiB. "hfsplus-files" writes the same
// lines for the HFS+ volume of a DMG file (any kind that dc_fs reads) or of a raw disk or volume image file, and a
// first line with "HFS+" or "HFSX" and the label. "ensoniq-files" writes the same lines for the Ensoniq EPS, ASR or
// VFX-SD disk of a raw floppy image file, and a first line with "Ensoniq EPS" or "Ensoniq VFX" and the label. "hfe"
// decodes the MFM sectors of an HFE floppy image and writes the version, the tracks, the sides, the sectors on a track,
// the sector size, the missing and bad sectors, and the FNV-1a 64-bit hash of the flat image. With OUTPUT, it also
// writes the flat image to that file. "e4-files" writes the same lines for the folders and files of an E-mu E4 volume
// (a raw image file of 512-byte blocks, or of 2048-byte CD-ROM sectors), and a first line with "E4", the folders and
// the files. "e4-bank" writes one line for each item of an E-mu E4 bank file or an Emulator X bank or sample file
// (type, number, name, and for a sample the rate, the channels, the frames and the loop), and with FOLDER writes each
// sample there as a WAV file named by its number. "d64-files" writes the same lines for the files of a Commodore 1541
// disk image (D64), and a first line with "D64", the tracks and the disk name. "d64-make OUTPUT LABEL ID [NAME TYPE
// FILE]..." makes a new 35-track D64 image with make_d64_image(): each file gets its name, its type ("p" PRG, "s" SEQ
// or "u" USR) and the bytes of FILE. "floppy-edit" runs the lines of SCRIPT on the FAT12 or FAT16 image file IMAGE and
// writes the image again. Each line has fields separated by tab characters: "new FORMAT LABEL" (a new image of a floppy
// format, by its name or its size in bytes), "add PATH FILE", "mkdir PATH", "rm PATH", "mv PATH NAME", "label TEXT". It
// stops at the first line that fails. "fat-deleted" writes one line for each deleted file or folder that
// FatVolume::deleted() finds in the FAT volume of a volume image file: the path, the type (d or f), the confidence, and
// the size and the FNV-1a 64-bit hash of a file. The fields are separated by tab characters. "exfat-deleted" writes the
// same lines for the exFAT volume of a volume image file (ExfatVolume::deleted()). "ntfs-deleted" writes the same lines
// for the NTFS volume of a volume image file (NtfsVolume::deleted()). "lost" writes the same lines for the files that
// find_lost_files() finds in the free space of a FAT, exFAT or NTFS volume image file, or in the whole file when it has
// none of them. Its first line gives the kind of space. "sessions" reads a user-data image file of 2048-byte blocks
// where block N is sector N (the sessions of a multisession disc, with zero blocks between them), finds the ISO 9660
// volume of each session with a full scan (find_session_volumes()), and writes one line for each volume: "session", the
// number, the first block, the blocks and the label. Then it writes the files of the earlier sessions
// (earlier_session_files()) as "fat-deleted" does, with the session number and "replaced" or "deleted" before each
// line. "partitions" reads the partition table of a raw disk image file (not a disc image container) and writes the
// scheme, then one line for each partition: the number, the first 512-byte sector, the 512-byte sectors, the type (the
// MBR type byte in hexadecimal, the GPT type GUID or the Apple type) and the name. The fields are separated by tab
// characters. "check" runs the read-only consistency check of the volume of a volume image file, or of partition N of a
// disk image file with "--partition N" (check_volume()), and writes the report as text, or as JSON with "--json".
// "--deep" also expands each compression unit of the compressed files (CheckOptions::deep). Its exit code is 0 for a
// volume without problems and 4 for a volume with problems. "repair" repairs the volume of an image file, or of
// partition N, in place (repair_volume()): FAT, exFAT, ext2, ext3, ext4, HFS+ and NTFS. A repair can lose data, so it
// writes only with
// "--yes"; without it, it writes the warning and stops with exit code 3. "--dry-run" writes the changes that it would
// make and changes nothing. The exit code is 0 when the volume is clean after the repair and 4 when it still has
// problems.

#include <deckcast/base/path.hpp>
#include <deckcast/formats/emu_bank.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/d64.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/emu_e4.hpp>
#include <deckcast/fs/encrypted_disc.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/hfs.hpp>
#include <deckcast/fs/hfsplus.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/nero.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/xdvdfs.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace dc;
using namespace dc::fs;

/// Writes the sessions and the tracks of an image.
void print_layout(const DiscLayout& l) {
    for (const auto& s : l.sessions) {
        std::printf("Session %d: lead-out %d, disc type %02Xh\n", s.number, s.leadout, s.disc_type);
    }
    for (const auto& t : l.tracks) {
        std::printf("Track %02d: session %d, %s, control %X, pregap %d, start %d, end %d%s%s\n", t.number, t.session,
                    to_string(t.mode), t.control, t.pregap, t.start, t.end, t.isrc.empty() ? "" : ", ISRC ",
                    t.isrc.c_str());
    }
    if (!l.catalog.empty()) {
        std::printf("Catalog: %s\n", l.catalog.c_str());
    }
    if (l.estimated) {
        std::printf("Layout: estimated from the sectors (the descriptor of the container is not read)\n");
    }
}

/// Writes the number, the mode, the start, the end and the hash of the user data of each track.
int print_tracks(DiscImage& image) {
    std::vector<u8> raw(kRawSectorBytes);
    for (const auto& t : image.layout().tracks) {
        u64 hash = 0xCBF29CE484222325ULL;
        for (s32 lba = t.start; lba < t.end; ++lba) {
            if (auto r = image.read_raw(lba, 1, raw); !r.ok()) {
                std::fprintf(stderr, "%s\n", r.error().message.c_str());
                return 1;
            }
            // Mode 1 and Mode 2 Form 1 user data start at byte 16 and 24; audio is all 2352 bytes.
            usize at = 0;
            usize n = kRawSectorBytes;
            if (t.mode == TrackMode::mode1) {
                at = 16;
                n = kUserSectorBytes;
            } else if (t.mode == TrackMode::mode2) {
                at = 24;
                n = kUserSectorBytes;
            }
            for (usize i = at; i < at + n; ++i) {
                hash = (hash ^ raw[i]) * 0x100000001B3ULL;
            }
        }
        std::printf("%d %s %d %d %016llx\n", t.number, t.mode == TrackMode::audio ? "audio" : "data", t.start, t.end,
                    static_cast<unsigned long long>(hash));
    }
    return 0;
}

/// Writes one line for each entry of a volume (ISO 9660, HFS or another file system): the path, the type, the size
/// and the hash.
int print_walk(Volume& v) {
    std::vector<u8> buffer(usize{1} << 16);
    std::string failure;
    auto walked = v.walk([&](const std::string& path, const Entry& entry) {
        if (entry.folder) {
            std::printf("%s\td\n", path.c_str());
            return true;
        }
        u64 hash = 0xCBF29CE484222325ULL;
        if (!entry.link.empty()) {
            for (const char c : entry.link) {
                hash = (hash ^ static_cast<u8>(c)) * 0x100000001B3ULL;
            }
            std::printf("%s\tl\t%zu\t%016llx\n", path.c_str(), entry.link.size(),
                        static_cast<unsigned long long>(hash));
            return true;
        }
        for (u64 at = 0; at < entry.size;) {
            auto n = v.read(entry, at, buffer);
            if (!n.ok() || n.value() == 0) {
                failure = path + ": " + (n.ok() ? std::string("the read stopped early") : n.error().message);
                return false;
            }
            for (usize i = 0; i < n.value(); ++i) {
                hash = (hash ^ buffer[i]) * 0x100000001B3ULL;
            }
            at += n.value();
        }
        std::printf("%s\tf\t%llu\t%016llx\n", path.c_str(), static_cast<unsigned long long>(entry.size),
                    static_cast<unsigned long long>(hash));
        return true;
    });
    if (!walked.ok()) {
        std::fprintf(stderr, "%s\n", walked.error().message.c_str());
        return 1;
    }
    if (!failure.empty()) {
        std::fprintf(stderr, "%s\n", failure.c_str());
        return 1;
    }
    return 0;
}

/// Writes the path, the type, and the size and the hash of each entry of the file system on the first data track.
int print_files(DiscImage& image) {
    const auto& tracks = image.layout().tracks;
    usize track = tracks.size();
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode != TrackMode::audio) {
            track = i;
            break;
        }
    }
    if (track == tracks.size()) {
        std::fputs("The image has no data track\n", stderr);
        return 1;
    }
    auto source = image.track_source(track);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_iso9660(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    auto& v = volume.value();
    const int status = print_walk(v);
    return status != 0 || v.damaged() ? 1 : 0;
}

/// Writes the entries of the HFS volume of the first data track, as print_files() does for ISO 9660.
int print_hfs_files(DiscImage& image) {
    const auto& tracks = image.layout().tracks;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode == TrackMode::audio) {
            continue;
        }
        auto source = image.track_source(i);
        if (!source.ok()) {
            std::fprintf(stderr, "%s\n", source.error().message.c_str());
            return 1;
        }
        auto volume = open_hfs(*source.value());
        if (!volume.ok()) {
            std::fprintf(stderr, "%s\n", volume.error().message.c_str());
            return 1;
        }
        return print_walk(volume.value());
    }
    std::fputs("The image has no data track\n", stderr);
    return 1;
}

/// Writes the entries of a file system of a game console on the first data track, as print_files() does for ISO 9660,
/// after a line with the file system and its label. key_file has the keys of a Wii, Wii U or PlayStation 3 disc, or it
/// is nullptr.
int print_game_files(DiscImage& image, const char* key_file) {
    const auto& tracks = image.layout().tracks;
    const auto data =
        std::find_if(tracks.begin(), tracks.end(), [](const ImageTrack& t) { return t.mode != TrackMode::audio; });
    if (data == tracks.end()) {
        std::fputs("The image has no data track\n", stderr);
        return 1;
    }
    auto source = image.track_source(static_cast<usize>(data - tracks.begin()));
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    /// Writes one volume after its first line. A damaged volume gives a bad exit code.
    const auto print = [](auto& volume, const char* name, const std::string& label) {
        if (!volume.ok()) {
            std::fprintf(stderr, "%s\n", volume.error().message.c_str());
            return 1;
        }
        std::printf("%s\t%s\n", name, label.c_str());
        const int status = print_walk(volume.value());
        return status != 0 || volume.value().info().damaged ? 1 : 0;
    };
    if (has_opera(*source.value())) {
        auto volume = open_opera(*source.value());
        return print(volume, "3DO", volume.ok() ? volume.value().info().label : std::string());
    }
    if (find_xdvdfs(*source.value())) {
        auto volume = open_xdvdfs(*source.value());
        return print(volume, "XDVDFS", std::string());
    }
    if (key_file != nullptr) {
        const auto keys = read_disc_keys(path_from_utf8(key_file));
        if (!keys.ok()) {
            std::fprintf(stderr, "%s\n", keys.error().message.c_str());
            return 1;
        }
        auto disc = std::move(source).value();
        if (open_ps3_disc(disc, keys.value()) != Ps3Disc::other) {
            auto iso = open_iso9660(*disc);
            std::puts("PlayStation 3\t");
            return iso.ok() ? print_walk(iso.value()) : 1;
        }
        const bool wii_u = has_wii_u_disc(*disc);
        auto parts = wii_u ? open_wii_u_disc(*disc, keys.value()) : open_wii_disc(*disc, keys.value());
        if (!parts.ok() || parts.value()->locked() > 0) {
            std::fputs("The keys do not open the disc\n", stderr);
            return 1;
        }
        std::printf("%s\t\n", wii_u ? "Wii U" : "Wii");
        return print_walk(*parts.value());
    }
    auto volume = open_nintendo_disc(*source.value());
    return print(volume, "GameCube", volume.ok() ? volume.value().info().title : std::string());
}

/// Reads all of a fork of an archive entry and adds its bytes to an FNV-1a hash. It writes the error and gives false
/// when a read fails.
bool hash_fork(Archive& a, usize index, u64 size, ArchiveFork fork, std::vector<u8>& buffer, u64& hash) {
    for (u64 at = 0; at < size;) {
        auto n = a.read(index, at, buffer, fork);
        if (!n.ok() || n.value() == 0) {
            std::fprintf(stderr, "%s: %s\n", a.entries()[index].path.c_str(),
                         n.ok() ? "the read stopped early" : n.error().message.c_str());
            return false;
        }
        for (usize k = 0; k < n.value(); ++k) {
            hash = (hash ^ buffer[k]) * 0x100000001B3ULL;
        }
        at += n.value();
    }
    return true;
}

/// Writes the format, the filters and the entries of an archive, as print_files() does for ISO 9660.
int print_archive_files(const char* file) {
    auto opened = open_archive(path_from_utf8(file));
    if (!opened.ok()) {
        std::fprintf(stderr, "%s\n", opened.error().message.c_str());
        return 1;
    }
    Archive& a = *opened.value();
    std::string filters;
    for (const std::string& f : a.info().filters) {
        filters += (filters.empty() ? "" : ",") + f;
    }
    std::printf("%s\t%s\n", to_string(a.info().format), filters.c_str());
    std::vector<u8> buffer(usize{1} << 16);
    for (usize i = 0; i < a.entries().size(); ++i) {
        const ArchiveEntry& e = a.entries()[i];
        u64 hash = 0xCBF29CE484222325ULL;
        if (e.folder) {
            std::printf("/%s\td\n", e.path.c_str());
            continue;
        }
        if (!e.link.empty()) {
            for (const char c : e.link) {
                hash = (hash ^ static_cast<u8>(c)) * 0x100000001B3ULL;
            }
            std::printf("/%s\tl\t%zu\t%016llx\n", e.path.c_str(), e.link.size(), static_cast<unsigned long long>(hash));
            continue;
        }
        if (!hash_fork(a, i, e.size, ArchiveFork::data, buffer, hash)) {
            return 1;
        }
        std::printf("/%s\tf\t%llu\t%016llx\n", e.path.c_str(), static_cast<unsigned long long>(e.size),
                    static_cast<unsigned long long>(hash));
        if (e.resource_size > 0) {
            u64 resource_hash = 0xCBF29CE484222325ULL;
            if (!hash_fork(a, i, e.resource_size, ArchiveFork::resource, buffer, resource_hash)) {
                return 1;
            }
            std::printf("/%s\tr\t%llu\t%016llx\n", e.path.c_str(), static_cast<unsigned long long>(e.resource_size),
                        static_cast<unsigned long long>(resource_hash));
        }
    }
    return 0;
}

/// Writes the kind, the label and the entries of the HFS+ volume of a DMG file or a raw image file.
int print_hfsplus_files(const char* file) {
    const auto path = path_from_utf8(file);
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::unique_ptr<BlockSource> source;
    if (ext == ".dmg" || ext == ".sparseimage") {
        auto dmg = open_dmg_source(path);
        if (dmg.ok()) {
            source = std::move(dmg.value());
        } else if (ext == ".sparseimage") {
            std::fprintf(stderr, "%s\n", dmg.error().message.c_str());
            return 1;
        }
    }
    // A read-write DMG (UDRW) has no UDIF trailer: it is a raw image.
    if (!source) {
        auto raw = FileSource::open(path, 512);
        if (!raw.ok()) {
            std::fprintf(stderr, "%s\n", raw.error().message.c_str());
            return 1;
        }
        source = std::move(raw.value());
    }
    auto volume = open_hfsplus(*source);
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("%s\t%s\n", volume.value().info().hfsx ? "HFSX" : "HFS+", volume.value().info().label.c_str());
    return print_walk(volume.value());
}

/// Decodes an HFE file and writes its geometry and the hash of its flat image, and the image to output when given.
int print_hfe(const char* file, const char* output) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto disk = decode_hfe(bytes);
    if (!disk.ok()) {
        std::fprintf(stderr, "%s\n", disk.error().message.c_str());
        return 1;
    }
    const auto& d = disk.value();
    u64 hash = 0xCBF29CE484222325ULL;
    for (const u8 b : d.image) {
        hash = (hash ^ b) * 0x100000001B3ULL;
    }
    std::printf("HFEv%d\t%u\t%u\t%u\t%u\t%u\t%zu\t%zu\t%016llx\n", d.info.version, d.cylinders, d.heads,
                d.sectors_per_track, d.sector_size, d.missing, d.bad_sectors.size(), d.image.size(),
                static_cast<unsigned long long>(hash));
    if (output != nullptr) {
        std::ofstream out(path_from_utf8(output), std::ios::binary);
        out.write(reinterpret_cast<const char*>(d.image.data()), static_cast<std::streamsize>(d.image.size()));
        if (!out) {
            std::fprintf(stderr, "Cannot write %s\n", output);
            return 1;
        }
    }
    return 0;
}

/// Makes a D64 image from the arguments (name, type letter and file for each file) and writes it to the output.
int make_d64(int argc, char** argv) {
    if (argc < 5 || (argc - 5) % 3 != 0) {
        std::fprintf(stderr, "d64-make needs OUTPUT LABEL ID and then NAME TYPE FILE for each file\n");
        return 2;
    }
    std::vector<D64NewFile> files;
    for (int i = 5; i + 2 < argc; i += 3) {
        D64NewFile f;
        f.name = argv[i];
        const std::string type = argv[i + 1];
        f.type = type == "s" ? 0x81 : type == "u" ? 0x83 : 0x82;
        std::ifstream in(path_from_utf8(argv[i + 2]), std::ios::binary);
        f.data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        files.push_back(std::move(f));
    }
    auto image = make_d64_image(argv[3], argv[4], files);
    if (!image.ok()) {
        std::fprintf(stderr, "%s\n", image.error().message.c_str());
        return 1;
    }
    std::ofstream out(path_from_utf8(argv[2]), std::ios::binary);
    out.write(reinterpret_cast<const char*>(image.value().data()), static_cast<std::streamsize>(image.value().size()));
    return out ? 0 : 1;
}

/// Writes the tracks, the disk name and the files of a D64 image file.
int print_d64_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 1);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_d64(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("D64\t%u\t%s\n", volume.value().info().tracks, volume.value().info().label.c_str());
    return print_walk(volume.value());
}

/// Writes the folder and file counts and the entries of the E-mu E4 volume of a raw image file (512-byte blocks).
int print_e4_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_emu_e4(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("E4\t%zu\t%zu\n", volume.value().info().folders, volume.value().info().files);
    return print_walk(volume.value());
}

/// Writes one line for each item of an E-mu E4 bank file or an Emulator X bank or sample file: the type, the number and
/// the name, and for a sample the rate, the channels, the frames and the loop. With a folder, it also writes each
/// sample there as a 16-bit WAV file.
int print_e4_bank(const char* file, const char* folder) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto bank = formats::read_emu_bank(bytes);
    if (!bank.ok()) {
        std::fprintf(stderr, "%s\n", bank.error().message.c_str());
        return 1;
    }
    for (const auto& item : bank.value().items) {
        std::printf("%s\t%u\t%s", item.type.c_str(), item.number, item.name.c_str());
        if (formats::emu_item_kind(item.type) == formats::EmuItemKind::sample) {
            auto info = formats::emu_sample_info(bytes, item);
            if (!info.ok()) {
                std::fprintf(stderr, "%s\n", info.error().message.c_str());
                return 1;
            }
            const auto& i = info.value();
            std::printf("\t%u\t%u\t%llu\t%s\t%llu\t%llu", i.sample_rate, unsigned{i.channels},
                        static_cast<unsigned long long>(i.frames), i.loop ? "loop" : "-",
                        static_cast<unsigned long long>(i.loop_start), static_cast<unsigned long long>(i.loop_end));
            if (folder != nullptr) {
                auto audio = formats::decode_emu_sample(bytes, item);
                const auto out = path_from_utf8(folder) / (std::to_string(item.number) + ".wav");
                if (!audio.ok() || !formats::write_wav(out, audio.value(), formats::SampleFormat::int16).ok()) {
                    std::fprintf(stderr, "Cannot write the sample %u\n", item.number);
                    return 1;
                }
            }
        }
        std::printf("\n");
    }
    return 0;
}

/// Writes the family, the label and the entries of the Ensoniq disk of a raw floppy image file.
int print_ensoniq_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_ensoniq(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("%s\t%s\n", volume.value().info().family == EnsoniqFamily::vfx ? "Ensoniq VFX" : "Ensoniq EPS",
                volume.value().info().label.c_str());
    return print_walk(volume.value());
}

/// Writes the type, the label and the entries of the FAT volume of a volume image file.
int print_fat_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_fat(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("%s\t%s\n", to_string(volume.value().info().type), volume.value().info().label.c_str());
    return print_walk(volume.value());
}

/// Writes one line for each recovered file or folder: the path, the type, the confidence, and the size and the hash
/// of a file.
int print_recovered(const std::vector<RecoveredFile>& items, BlockSource& source) {
    std::vector<u8> buffer(usize{1} << 16);
    for (const auto& item : items) {
        if (item.entry.folder) {
            std::printf("%s\td\t%s\n", item.path.c_str(), to_string(item.confidence));
            continue;
        }
        u64 hash = 0xCBF29CE484222325ULL;
        for (u64 at = 0; at < item.entry.size;) {
            auto n = read_recovered(source, item, at, buffer);
            if (!n.ok() || n.value() == 0) {
                std::fprintf(stderr, "%s: %s\n", item.path.c_str(),
                             n.ok() ? "the read stopped early" : n.error().message.c_str());
                return 1;
            }
            for (usize i = 0; i < n.value(); ++i) {
                hash = (hash ^ buffer[i]) * 0x100000001B3ULL;
            }
            at += n.value();
        }
        std::printf("%s\tf\t%s\t%llu\t%016llx\n", item.path.c_str(), to_string(item.confidence),
                    static_cast<unsigned long long>(item.entry.size), static_cast<unsigned long long>(hash));
    }
    return 0;
}

/// Writes one line for each deleted file or folder that the deleted() scan of a volume finds, as print_recovered()
/// does.
template <typename Reader>
int print_deleted(Reader& volume, BlockSource& source) {
    auto items = volume.deleted();
    if (!items.ok()) {
        std::fprintf(stderr, "%s\n", items.error().message.c_str());
        return 1;
    }
    return print_recovered(items.value(), source);
}

/// Writes the lost files of the free space of a FAT, exFAT or NTFS volume image file, or of the whole file when it
/// has none of them, as print_recovered() does. The first line gives the kind of space that was searched.
int print_lost(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    BlockSource& s = *source.value();
    Result<std::vector<Extent>> space = std::vector<Extent>{{0, s.block_count() * s.block_size()}};
    const char* kind = "raw";
    if (has_ntfs(s)) {
        auto v = open_ntfs(s);
        space = v.ok() ? v.value().free_space() : Result<std::vector<Extent>>(v.error());
        kind = "NTFS free space";
    } else if (has_exfat(s)) {
        auto v = open_exfat(s);
        space = v.ok() ? v.value().free_space() : Result<std::vector<Extent>>(v.error());
        kind = "exFAT free space";
    } else if (has_fat(s)) {
        auto v = open_fat(s);
        space = v.ok() ? v.value().free_space() : Result<std::vector<Extent>>(v.error());
        kind = "FAT free space";
    }
    if (!space.ok()) {
        std::fprintf(stderr, "%s\n", space.error().message.c_str());
        return 1;
    }
    auto items = find_lost_files(s, space.value());
    if (!items.ok()) {
        std::fprintf(stderr, "%s\n", items.error().message.c_str());
        return 1;
    }
    std::printf("%s\n", kind);
    return print_recovered(items.value(), s);
}

/// Writes the session volumes of a user-data image file and the files of its earlier sessions.
int print_sessions(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 2048);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    BlockSource& s = *source.value();
    SessionScanOptions options;
    options.full_scan = true;
    auto volumes = find_session_volumes(s, {}, options);
    if (!volumes.ok()) {
        std::fprintf(stderr, "%s\n", volumes.error().message.c_str());
        return 1;
    }
    for (const auto& v : volumes.value()) {
        std::printf("session\t%d\t%llu\t%llu\t%s\n", v.session, static_cast<unsigned long long>(v.start),
                    static_cast<unsigned long long>(v.blocks), v.label.c_str());
    }
    auto items = earlier_session_files(s, volumes.value());
    if (!items.ok()) {
        std::fprintf(stderr, "%s\n", items.error().message.c_str());
        return 1;
    }
    for (const auto& item : items.value()) {
        std::printf("%d\t%s\t", item.session, item.replaced ? "replaced" : "deleted");
        if (const int status = print_recovered({item}, s); status != 0) {
            return status;
        }
    }
    return 0;
}

/// Writes the deleted files and folders of the FAT volume of a volume image file.
int print_fat_deleted(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_fat(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    return print_deleted(volume.value(), *source.value());
}

/// Writes the deleted files and folders of the exFAT volume of a volume image file.
int print_exfat_deleted(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_exfat(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    return print_deleted(volume.value(), *source.value());
}

/// Writes the deleted files and folders of the NTFS volume of a volume image file.
int print_ntfs_deleted(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_ntfs(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    return print_deleted(volume.value(), *source.value());
}

/// Writes the label and the entries of the exFAT volume of a volume image file.
int print_exfat_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_exfat(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    std::printf("exFAT\t%s\n", volume.value().info().label.c_str());
    return print_walk(volume.value());
}

/// Writes the version, the label and the entries of the NTFS volume of a volume image file.
int print_ntfs_files(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto volume = open_ntfs(*source.value());
    if (!volume.ok()) {
        std::fprintf(stderr, "%s\n", volume.error().message.c_str());
        return 1;
    }
    const auto& info = volume.value().info();
    std::printf("NTFS %u.%u\t%s\n", info.major, info.minor, info.label.c_str());
    return print_walk(volume.value());
}

/// Finds the byte offset and the bytes of partition N of a disk image (or the whole source for N = 0). The bytes of an
/// NTFS backup boot sector after the volume are not part of the range. It writes the error and gives false.
bool partition_range(BlockSource& source, u32 partition, u64& offset, u64& bytes) {
    offset = 0;
    bytes = source.block_count() * source.block_size();
    if (partition == 0) {
        return true;
    }
    auto table = read_partitions(source);
    if (!table.ok()) {
        std::fprintf(stderr, "%s\n", table.error().message.c_str());
        return false;
    }
    const auto& parts = table.value().partitions;
    const auto it = std::find_if(parts.begin(), parts.end(), [&](const Partition& p) { return p.number == partition; });
    if (it == parts.end()) {
        std::fprintf(stderr, "The disk has no partition %u\n", partition);
        return false;
    }
    offset = it->offset;
    bytes = it->bytes;
    return true;
}

/// Repairs the volume of an image file, or of a partition of a disk image file, in place (repair_volume()). Without
/// yes and dry_run it writes the warning of repair_warning_text() and gives 3.
int print_repair(const char* file, bool json, u32 partition, bool dry_run, bool yes) {
    if (!yes && !dry_run) {
        std::fprintf(stderr, "%.*s\nAdd --yes to repair the volume, or --dry-run to see the changes first.\n",
                     static_cast<int>(repair_warning_text().size()), repair_warning_text().data());
        return 3;
    }
    auto drive = FileDrive::open(path_from_utf8(file), dry_run ? DriveAccess::read_only : DriveAccess::read_write);
    if (!drive.ok()) {
        std::fprintf(stderr, "%s\n", drive.error().message.c_str());
        return 1;
    }
    u64 offset = 0;
    u64 bytes = 0;
    {
        RawDriveSource source(std::make_unique<BorrowedDrive>(*drive.value()));
        if (!partition_range(source, partition, offset, bytes)) {
            return 1;
        }
    }
    RepairOptions options;
    options.dry_run = dry_run;
    auto report = repair_volume(*drive.value(), offset, bytes, options);
    if (!report.ok()) {
        std::fprintf(stderr, "%s\n", report.error().message.c_str());
        return 1;
    }
    const std::string text = json ? repair_report_json(report.value()) + "\n" : repair_report_text(report.value());
    std::fputs(text.c_str(), stdout);
    const ConsistencyReport& last = dry_run ? report.value().before : report.value().after;
    return last.clean() ? 0 : 4;
}

/// Checks the volume of a volume image file (check_volume()), or of a partition of a disk image file with
/// "--partition N", and writes the report as text, or as JSON with "--json". "--deep" sets CheckOptions::deep. The exit
/// code is 0 for a volume without problems, 4 for a volume with problems, and 1 when the check cannot run.
int print_check(const char* file, bool json, u32 partition, bool deep) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    BlockSource* volume = source.value().get();
    std::optional<RangeSource> range;
    if (partition != 0) {
        u64 offset = 0;
        u64 bytes = 0;
        if (!partition_range(*source.value(), partition, offset, bytes)) {
            return 1;
        }
        // The backup boot sector of NTFS is after the last sector of the volume: give the range one more sector.
        range.emplace(*source.value(), offset / 512, bytes / 512 + 1);
        volume = &*range;
    }
    CheckOptions options;
    options.deep = deep;
    auto report = check_volume(*volume, options);
    if (!report.ok()) {
        std::fprintf(stderr, "%s\n", report.error().message.c_str());
        return 1;
    }
    const std::string text =
        json ? consistency_report_json(report.value()) + "\n" : consistency_report_text(report.value());
    std::fputs(text.c_str(), stdout);
    return report.value().clean() ? 0 : 4;
}

/// Writes the partition table of a raw disk image file.
int print_partitions(const char* file) {
    auto source = FileSource::open(path_from_utf8(file), 512);
    if (!source.ok()) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    auto table = read_partitions(*source.value());
    if (!table.ok()) {
        std::fprintf(stderr, "%s\n", table.error().message.c_str());
        return 1;
    }
    const auto& t = table.value();
    std::printf("%s%s\n", to_string(t.scheme), t.backup_gpt ? " backup" : "");
    for (const auto& p : t.partitions) {
        std::string type;
        if (t.scheme == PartitionScheme::mbr) {
            std::array<char, 8> hex{};
            std::snprintf(hex.data(), hex.size(), "%02x", p.mbr_type);
            type = hex.data();
        } else if (t.scheme == PartitionScheme::gpt) {
            type = guid_text(p.type_guid);
        } else {
            type = p.type;
        }
        std::printf("%u\t%llu\t%llu\t%s\t%s\n", p.number, static_cast<unsigned long long>(p.offset / 512),
                    static_cast<unsigned long long>(p.bytes / 512), type.c_str(), p.name.c_str());
    }
    return 0;
}

}  // namespace

/// Reads a whole file, or gives an empty optional when it cannot be read.
std::optional<std::vector<u8>> slurp(const std::string& file) {
    std::ifstream in(path_from_utf8(file), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    return std::vector<u8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// Splits a line at the tab characters.
std::vector<std::string> tab_fields(const std::string& line) {
    std::vector<std::string> out(1);
    for (const char c : line) {
        if (c == '\t') {
            out.emplace_back();
        } else if (c != '\r') {
            out.back() += c;
        }
    }
    return out;
}

/// Runs the script lines on the image and writes it.
int edit_floppy(const char* image_file, const char* script_file) {
    std::ifstream script(path_from_utf8(script_file));
    if (!script) {
        std::fprintf(stderr, "Cannot read %s\n", script_file);
        return 1;
    }
    std::optional<FatImage> image;
    if (auto bytes = slurp(image_file); bytes && !bytes->empty()) {
        auto opened = FatImage::open(std::move(*bytes));
        if (!opened.ok()) {
            std::fprintf(stderr, "%s\n", opened.error().message.c_str());
            return 1;
        }
        image.emplace(std::move(opened).value());
    }
    std::string line;
    while (std::getline(script, line)) {
        const auto f = tab_fields(line);
        Result<void> done;
        if (f[0] == "new" && f.size() >= 2) {
            const FloppyFormat* format = find_floppy_format(std::string_view(f[1]));
            if (format == nullptr && !f[1].empty() && f[1].find_first_not_of("0123456789") == std::string::npos) {
                format = find_floppy_format(u64{std::stoull(f[1])});
            }
            if (format == nullptr) {
                std::fprintf(stderr, "No floppy format has the name or the size %s\n", f[1].c_str());
                return 1;
            }
            FloppyOptions options;
            options.label = f.size() >= 3 ? f[2] : "";
            options.volume_id = 0x12345678;
            auto made = make_floppy_image(*format, options);
            if (made.ok()) {
                auto opened = FatImage::open(std::move(made).value());
                if (opened.ok()) {
                    image.emplace(std::move(opened).value());
                }
            }
            if (!image) {
                std::fprintf(stderr, "Cannot make the image\n");
                return 1;
            }
            continue;
        }
        if (!image) {
            std::fprintf(stderr, "No image is open\n");
            return 1;
        }
        if (f[0] == "add" && f.size() >= 3) {
            auto data = slurp(f[2]);
            if (!data) {
                std::fprintf(stderr, "Cannot read %s\n", f[2].c_str());
                return 1;
            }
            done = image->add_file(f[1], *data, DateTime{2024, 1, 2, 3, 4, 6, 0});
        } else if (f[0] == "mkdir" && f.size() >= 2) {
            done = image->make_folder(f[1], DateTime{2024, 1, 2, 3, 4, 6, 0}, true);
        } else if (f[0] == "rm" && f.size() >= 2) {
            done = image->remove(f[1]);
        } else if (f[0] == "mv" && f.size() >= 3) {
            done = image->rename(f[1], f[2]);
        } else if (f[0] == "label" && f.size() >= 2) {
            done = image->set_label(f[1]);
        } else if (!f[0].empty()) {
            std::fprintf(stderr, "Unknown line: %s\n", line.c_str());
            return 1;
        }
        if (!done.ok()) {
            std::fprintf(stderr, "%s: %s\n", line.c_str(), done.error().message.c_str());
            return 1;
        }
    }
    if (!image) {
        return 1;
    }
    std::ofstream out(path_from_utf8(image_file), std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(image->bytes().data()),
              static_cast<std::streamsize>(image->bytes().size()));
    return out ? 0 : 1;
}

/// Runs the command of the command line.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs(
            "Usage: dc_disc_image info IMAGE | tracks IMAGE | files IMAGE | hfs-files IMAGE | fat-files VOLUME | "
            "fat-deleted VOLUME | exfat-deleted VOLUME | ntfs-deleted VOLUME | lost FILE | sessions FILE | "
            "exfat-files VOLUME | ntfs-files VOLUME | ensoniq-files FLOPPY | d64-files D64 | e4-files IMAGE | e4-bank "
            "E4B [FOLDER] | hfe HFE [OUTPUT] | floppy-edit IMAGE SCRIPT | "
            "hfsplus-files IMAGE | "
            "archive-files "
            "ARCHIVE | partitions DISK | check IMAGE [--json] [--deep] [--partition N] | "
            "repair IMAGE [--yes] [--dry-run] [--json] [--partition N] | "
            "convert IMAGE OUTPUT\n",
            stderr);
        return 2;
    }
    const std::string command = argv[1];
    if (command == "fat-files") {
        return print_fat_files(argv[2]);
    }
    if (command == "floppy-edit" && argc >= 4) {
        return edit_floppy(argv[2], argv[3]);
    }
    if (command == "hfe") {
        return print_hfe(argv[2], argc >= 4 ? argv[3] : nullptr);
    }
    if (command == "d64-make") {
        return make_d64(argc, argv);
    }
    if (command == "d64-files") {
        return print_d64_files(argv[2]);
    }
    if (command == "e4-bank") {
        return print_e4_bank(argv[2], argc >= 4 ? argv[3] : nullptr);
    }
    if (command == "e4-files") {
        return print_e4_files(argv[2]);
    }
    if (command == "ensoniq-files") {
        return print_ensoniq_files(argv[2]);
    }
    if (command == "fat-deleted") {
        return print_fat_deleted(argv[2]);
    }
    if (command == "sessions") {
        return print_sessions(argv[2]);
    }
    if (command == "lost") {
        return print_lost(argv[2]);
    }
    if (command == "ntfs-deleted") {
        return print_ntfs_deleted(argv[2]);
    }
    if (command == "exfat-deleted") {
        return print_exfat_deleted(argv[2]);
    }
    if (command == "exfat-files") {
        return print_exfat_files(argv[2]);
    }
    if (command == "ntfs-files") {
        return print_ntfs_files(argv[2]);
    }
    if (command == "archive-files") {
        return print_archive_files(argv[2]);
    }
    if (command == "hfsplus-files") {
        return print_hfsplus_files(argv[2]);
    }
    if (command == "partitions") {
        return print_partitions(argv[2]);
    }
    if (command == "check") {
        bool json = false;
        bool deep = false;
        u32 partition = 0;
        for (int i = 3; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--json") {
                json = true;
            } else if (arg == "--deep") {
                deep = true;
            } else if (arg == "--partition" && i + 1 < argc) {
                partition = static_cast<u32>(std::strtoul(argv[++i], nullptr, 10));
            }
        }
        return print_check(argv[2], json, partition, deep);
    }
    if (command == "repair") {
        bool json = false;
        bool dry_run = false;
        bool yes = false;
        u32 partition = 0;
        for (int i = 3; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--json") {
                json = true;
            } else if (arg == "--dry-run") {
                dry_run = true;
            } else if (arg == "--yes") {
                yes = true;
            } else if (arg == "--partition" && i + 1 < argc) {
                partition = static_cast<u32>(std::strtoul(argv[++i], nullptr, 10));
            }
        }
        return print_repair(argv[2], json, partition, dry_run, yes);
    }
    auto image = open_disc_image(path_from_utf8(argv[2]));
    if (!image.ok()) {
        std::fprintf(stderr, "%s\n", image.error().message.c_str());
        return 1;
    }
    if (command == "info") {
        std::printf("Format: %s\n", to_string(detect_image_format(path_from_utf8(argv[2]))));
        print_layout(image.value()->layout());
        return 0;
    }
    if (command == "tracks") {
        return print_tracks(*image.value());
    }
    if (command == "files") {
        return print_files(*image.value());
    }
    if (command == "game-files") {
        return print_game_files(*image.value(), argc > 3 ? argv[3] : nullptr);
    }
    if (command == "hfs-files") {
        return print_hfs_files(*image.value());
    }
    if (command == "convert" && argc >= 4) {
        auto out = path_from_utf8(argv[3]);
        const auto ext = out.extension().string();
        Result<void> written;
        if (ext == ".ccd") {
            written = write_clonecd(out, *image.value());
        } else if (ext == ".nrg") {
            written = write_nero(out, *image.value());
        } else if (ext == ".cdi") {
            written = write_discjuggler(out, *image.value());
        } else if (ext == ".mds") {
            written = write_alcohol(out, *image.value());
        } else if (ext == ".ibp") {
            written = write_ibp(out, *image.value());
        } else if (ext == ".ibdat") {
            written = write_ib_dump(out, *image.value());
        } else if (ext.rfind(".dmg", 0) == 0) {
            // .dmg is zlib; .dmgraw, .dmgbz2, .dmglzfse and .dmglzma name the other chunk types.
            DmgOptions options;
            options.compression = ext == ".dmgraw"     ? DmgCompression::raw
                                  : ext == ".dmgbz2"   ? DmgCompression::bzip2
                                  : ext == ".dmglzfse" ? DmgCompression::lzfse
                                  : ext == ".dmglzma"  ? DmgCompression::lzma
                                                       : DmgCompression::zlib;
            written = write_dmg(out.replace_extension(".dmg"), *image.value(), options);
        } else {
            written = write_user_data_image(out, *image.value());
        }
        if (!written.ok()) {
            std::fprintf(stderr, "%s\n", written.error().message.c_str());
            return 1;
        }
        return 0;
    }
    std::fputs(
        "Usage: dc_disc_image info IMAGE | tracks IMAGE | files IMAGE | hfs-files IMAGE | fat-files VOLUME | "
        "fat-deleted VOLUME | exfat-deleted VOLUME | ntfs-deleted VOLUME | lost FILE | sessions FILE | "
        "exfat-files VOLUME | ntfs-files VOLUME | ensoniq-files FLOPPY | d64-files D64 | e4-files IMAGE | e4-bank E4B "
        "[FOLDER] | hfe HFE [OUTPUT] | "
        "hfsplus-files IMAGE | "
        "archive-files "
        "ARCHIVE | partitions DISK | check IMAGE [--json] [--deep] [--partition N] | "
        "convert IMAGE OUTPUT\n",
        stderr);
    return 2;
}

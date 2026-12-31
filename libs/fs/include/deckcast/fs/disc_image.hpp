// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// One model of a CD in an image file, for all image containers: the sessions, the tracks with their modes, indexes
/// and ISRC, the catalogue number, CD-TEXT, and where the sectors and the sub-channel are in the files. A reader of
/// a container (CloneCD, CUE sheet, ...) gives a DiscImage. A DiscImage gives each sector as a raw 2352-byte sector
/// and its 96 bytes of sub-channel, so a writer of any container can take the sectors of any other container.
///
/// Addresses are logical block addresses (LBA): LBA 0 is the time 00:02:00 of the disc (150 frames).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dpm.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs {

class BlockSource;

/// The bytes of the sub-channel of one sector: 8 channels (P to W) of 12 bytes.
inline constexpr u32 kSubchannelBytes = 96;
/// The frames of 00:02:00, before LBA 0.
inline constexpr s32 kLbaOffset = 150;

/// The bits of the control field (Q sub-channel) of a track.
enum TrackControl : u8 {
    kControlPreEmphasis = 0x01,  ///< Audio with 50/15 µs pre-emphasis.
    kControlCopy = 0x02,         ///< Digital copy permitted.
    kControlData = 0x04,         ///< A data track.
    kControlFourChannel = 0x08,  ///< Four-channel audio.
};

/// The sector mode of a track.
enum class TrackMode : u8 {
    audio,  ///< CD-DA: 2352 bytes of audio samples.
    mode1,  ///< CD-ROM Mode 1: 2048 bytes of user data.
    mode2,  ///< CD-ROM Mode 2 (CD-ROM XA Form 1 and Form 2, or formless): 2336 bytes after the header.
};

/// Gives the name of a mode: "Audio", "Mode 1" or "Mode 2".
[[nodiscard]] const char* to_string(TrackMode mode) noexcept;

/// One track of a disc image.
struct ImageTrack {
    int number{1};                     ///< The track number, 1 to 99.
    int session{1};                    ///< The session, from 1.
    TrackMode mode{TrackMode::audio};  ///< The sector mode.
    u8 control{0};                     ///< The TrackControl bits. A data track has kControlData.
    s32 pregap{0};                     ///< The first sector of the pregap (index 0). The same as start without one.
    s32 start{0};                      ///< The first sector of index 1.
    s32 end{0};                        ///< The sector after the last sector of the track.
    std::vector<s32> indexes;          ///< The first sector of index 2, 3, ... in order.
    std::string isrc;                  ///< The ISRC: 12 characters, or empty.
};

/// One session of a disc image.
struct ImageSession {
    int number{1};    ///< The session number, from 1.
    s32 leadout{0};   ///< The first sector of the lead-out of the session.
    u8 disc_type{0};  ///< The disc type of point A0h: 00h CD-DA or CD-ROM, 10h CD-i, 20h CD-ROM XA.
};

/// The layout of a disc image.
struct DiscLayout {
    std::vector<ImageSession> sessions;  ///< The sessions, in order.
    std::vector<ImageTrack> tracks;      ///< The tracks of all sessions, in order.
    std::string catalog;                 ///< The media catalogue number (13 digits), or empty.
    /// The CD-TEXT packs of the lead-in of the first session: 18 bytes for each pack, with the CRC.
    std::vector<u8> cd_text;
    /// Tells that the reader did not read the descriptor of the container: it made the layout from the sectors in
    /// the data (see deckcast/fs/raw_image.hpp). The tracks can be different from the tracks of the original disc.
    bool estimated{false};

    /// Gives the track (an index into tracks) that holds a sector, from its pregap to its end.
    [[nodiscard]] std::optional<usize> track_at(s32 lba) const noexcept;
    /// Gives the session (an index into sessions) of a session number.
    [[nodiscard]] std::optional<usize> session_index(int number) const noexcept;
    /// Gives the sector after the last sector of the disc: the lead-out of the last session.
    [[nodiscard]] s32 end() const noexcept { return sessions.empty() ? 0 : sessions.back().leadout; }
    /// Tells if the layout is usable: 1 to 99 tracks in order, each in a session, with
    /// pregap <= start <= each index < end, tracks that do not overlap, and each lead-out after its tracks.
    [[nodiscard]] bool valid() const noexcept;
};

/// How the sub-channel of a sector is stored.
enum class SubFormat : u8 {
    packed,  ///< P, Q, R, ..., W, 12 bytes each (as CloneCD .sub files).
    raw,     ///< 96 bytes; each byte has one bit of each channel (bit 7 is P), as READ CD gives it.
};

/// Where the sectors of a range of the disc are in the files of the image.
struct ImageExtent {
    s32 first{0};                      ///< The first sector.
    u32 count{0};                      ///< The sectors.
    usize file{0};                     ///< The file (an index into the files of the image).
    u64 offset{0};                     ///< The byte offset of the first sector in the file.
    u32 sector_bytes{2352};            ///< The stored bytes of a sector: 2352 (raw), 2336 (Mode 2) or 2048 (user data).
    u32 stride{2352};                  ///< The bytes from one sector to the next: sector_bytes and inline sub-channel.
    TrackMode mode{TrackMode::audio};  ///< The mode, to make a raw sector from 2048 or 2336 stored bytes.
    std::optional<usize> sub_file;     ///< The file of the sub-channel, when the image has it for these sectors.
    u64 sub_offset{0};                 ///< The byte offset of the sub-channel of the first sector.
    u32 sub_stride{kSubchannelBytes};  ///< The bytes from one sub-channel to the next.
    SubFormat sub_format{SubFormat::packed};  ///< The format of the stored sub-channel.
    bool big_endian{false};  ///< Audio samples stored big-endian (CUE MOTOROLA files): the bytes are swapped.
    /// Data sectors stored as they are on the disc, with the scrambler (see deckcast/fs/scrambled_image.hpp).
    bool scrambled{false};
};

/// Reads bytes of a file of an image from a byte offset into out. It must fill all of out.
using ImageReader = std::function<Result<void>(u64 offset, std::span<u8> out)>;

/// A disc in image files. A DiscImage is read only. One DiscImage must be used by one thread at a time.
class DiscImage {
public:
    /// Makes an image of a layout from files and the extents of the sectors in them. The files are opened on
    /// the first read.
    DiscImage(DiscLayout layout, std::vector<std::filesystem::path> files, std::vector<ImageExtent> extents);
    /// Makes an image whose files are read through readers, one for each file: for a container that keeps its
    /// sectors compressed. The files only name the sources.
    DiscImage(DiscLayout layout, std::vector<std::filesystem::path> files, std::vector<ImageReader> readers,
              std::vector<ImageExtent> extents);
    /// Closes the files.
    ~DiscImage();
    DiscImage(const DiscImage&) = delete;
    DiscImage& operator=(const DiscImage&) = delete;

    /// Gives the layout.
    [[nodiscard]] const DiscLayout& layout() const noexcept { return layout_; }
    /// Gives the files of the image.
    [[nodiscard]] const std::vector<std::filesystem::path>& files() const noexcept { return files_; }
    /// Gives the extents of the sectors.
    [[nodiscard]] const std::vector<ImageExtent>& extents() const noexcept { return extents_; }
    /// Tells if the image stores the sub-channel of all sectors of its tracks.
    [[nodiscard]] bool has_subchannel() const noexcept;
    /// Gives the measured angles of the sectors (DPM): from the DPM block of an MDS file, or from a DPM file next to
    /// the image (see formats::dpm_file_for()). It is empty when the image has none.
    [[nodiscard]] const formats::DpmData& dpm() const noexcept { return dpm_; }
    /// Sets the measured angles of the sectors.
    void set_dpm(formats::DpmData dpm) { dpm_ = std::move(dpm); }

    /// Reads count raw 2352-byte sectors from first into out (count * 2352 bytes). A sector of 2048 or 2336 stored
    /// bytes gets its sync, header, EDC and parity. A sector of a track that the files do not hold (a pregap that is
    /// not stored) is made: zeros for audio, an empty data sector for data. A sector outside the tracks of the disc
    /// gives ErrorCode::not_found; a failed read gives ErrorCode::io.
    Result<void> read_raw(s32 first, u32 count, std::span<u8> out);

    /// Reads the sub-channel of count sectors from first into out (count * 96 bytes, SubFormat::packed). When the
    /// image does not store it, the P and Q channels are made from the layout and R to W are zeros.
    Result<void> read_subchannel(s32 first, u32 count, std::span<u8> out);

    /// Gives a source of the 2048-byte user data of a Mode 1 or Mode 2 Form 1 track (an index into the tracks of
    /// the layout), from its index 1 to its end. Block 0 of the source is the sector start of the track. The source
    /// reads through this image, so the image must stay open while the source is used.
    [[nodiscard]] Result<std::unique_ptr<BlockSource>> track_source(usize track);

private:
    /// Reads bytes of a file of the image, through its reader or its stream.
    Result<void> read_bytes(usize file, u64 offset, std::span<u8> out);

    struct Files;
    DiscLayout layout_;
    std::vector<std::filesystem::path> files_;
    std::vector<ImageExtent> extents_;
    formats::DpmData dpm_;
    std::unique_ptr<Files> open_;
};

/// Gives the packed sub-channel (P to W, 12 bytes each) of raw sub-channel bytes (one bit of each channel per byte).
void pack_subchannel(std::span<const u8, kSubchannelBytes> raw, std::span<u8, kSubchannelBytes> packed) noexcept;
/// Gives the raw sub-channel bytes of a packed sub-channel.
void unpack_subchannel(std::span<const u8, kSubchannelBytes> packed, std::span<u8, kSubchannelBytes> raw) noexcept;

/// Gives the CRC of the Q sub-channel or of a CD-TEXT pack: CRC-16/CCITT (polynomial 1021h) of the bytes, inverted.
[[nodiscard]] u16 cd_crc16(std::span<const u8> bytes) noexcept;

/// Gives the 12 bytes of the Q sub-channel of a sector from the layout (ADR 1: the track, the index and the times),
/// with the CRC. In the program area only; a sector outside the tracks gives the times of the lead-out.
[[nodiscard]] std::array<u8, 12> make_q_subchannel(const DiscLayout& layout, s32 lba) noexcept;

/// Gives the minutes, seconds and frames of an LBA (LBA + 150 frames). A negative LBA after -150 gives the times
/// of the lead-in (LBA + 450150).
[[nodiscard]] std::array<u8, 3> lba_to_msf(s32 lba) noexcept;
/// Gives the LBA of minutes, seconds and frames: the inverse of lba_to_msf() for the program area.
[[nodiscard]] s32 msf_to_lba(u8 minutes, u8 seconds, u8 frames) noexcept;

/// The image containers that open_disc_image() knows.
enum class ImageFormat : u8 {
    unknown,      ///< Not a known container.
    clonecd,      ///< CloneCD: CCD, IMG and SUB files.
    cue,          ///< A CUE sheet with BIN files.
    iso,          ///< A plain file of 2048-byte sectors: one Mode 1 data track.
    toast,        ///< A Roxio Toast image (.toast): 2048-byte sectors of an ISO 9660, HFS or hybrid volume.
    cdr,          ///< An Apple CD/DVD master (.cdr): 2048-byte sectors, as an ISO file.
    dmg,          ///< An Apple disk image: UDIF (.dmg), sparse image or bundle, Disk Copy 4.2. See deckcast/fs/dmg.hpp.
    alcohol,      ///< An Alcohol 120% image: MDS and MDF files. See deckcast/fs/alcohol.hpp.
    nero,         ///< A Nero image (.nrg). See deckcast/fs/nero.hpp.
    discjuggler,  ///< A DiscJuggler image (.cdi). See deckcast/fs/discjuggler.hpp.
    ewf,          ///< An EnCase forensic image of sectors (.E01, .Ex01, .s01). See deckcast/fs/ewf.hpp.

    // Images without a descriptor, and other containers. See raw_image.hpp and disc_containers.hpp.
    gdi,              ///< A GD-ROM image: a .gdi file and its track files.
    scrambled,        ///< A scrambled CD dump (.scram, .scrap, .scm). See deckcast/fs/scrambled_image.hpp.
    raw,              ///< Raw 2352-byte or 2448-byte sectors (.tao, .dao, .raw, .2352, .2448, .bin, .img).
    blindwrite,       ///< A BlindWrite image (.b5t, .b5i, .b6t, .b6i).
    pinnacle,         ///< A Pinnacle InstantCopy image (.pdi).
    global_image,     ///< A Global Image image (.gi).
    winoncd,          ///< A WinOnCD image (.c2d).
    easy_cd_creator,  ///< An Easy CD Creator image (.cif).
    virtual_cd,       ///< A Virtual CD image (.vc4, and the older .fcd).
    gear,             ///< A Gear image (.p01).
    plextools,        ///< A PlexTools image (.pxi).
    prassi,           ///< A Prassi CD Right! or CD Rep image (.gcd).
    rimage,           ///< A Rimage image (.rmg).
    isobuster,        ///< An IsoBuster managed image: .ibp and .ibq files. See deckcast/fs/isobuster.hpp.
    isobuster_dump,   ///< An IsoBuster debug dump: .ibdat and .ibadr files.

    // Compressed ISOs and virtual disks. See packed_image.hpp and virtual_disk.hpp.
    cso,            ///< A CISO file (.cso), version 1 or 2. See deckcast/fs/packed_image.hpp.
    zso,            ///< A ZISO file (.zso): LZ4 blocks.
    jso,            ///< A JSO file (.jso): LZO or zlib blocks.
    dax,            ///< A DAX file (.dax): zlib frames.
    isz,            ///< A compressed ISO of UltraISO (.isz, with .i01 segments).
    gzip,           ///< A gzip file (.gz) that holds one image.
    bzip2,          ///< A bzip2 file (.bz2) that holds one image.
    zip,            ///< A ZIP archive (.zip) that holds an image.
    gcz,            ///< A GameCube or Wii image of Dolphin (.gcz). See deckcast/fs/packed_image.hpp.
    wbfs,           ///< A WBFS file (.wbfs, .wbf1, ...).
    nintendo_ciso,  ///< The CISO of a GameCube or Wii disc (.ciso).
    wux,            ///< A Wii U image without its double sectors (.wux).
    wia,            ///< A GameCube or Wii image of wit (.wia).
    rvz,            ///< A GameCube or Wii image of Dolphin (.rvz).
    chd,            ///< A CD, GD-ROM, DVD or hard disk of MAME (.chd).
    vhd,            ///< A Virtual PC disk (.vhd). See deckcast/fs/virtual_disk.hpp.
    vhdx,           ///< A Hyper-V disk (.vhdx).
    vmdk,           ///< A VMware disk (.vmdk).
    vdi,            ///< A VirtualBox disk (.vdi).
    qcow,           ///< A QEMU disk (.qcow or .qcow2).
};

/// Gives the name of a format, for example "CloneCD".
[[nodiscard]] const char* to_string(ImageFormat format) noexcept;

/// Gives the format of a file from its extension and its first bytes.
[[nodiscard]] ImageFormat detect_image_format(const std::filesystem::path& file);

/// The options of open_disc_image().
struct ImageOpenOptions {
    std::string password;  ///< The password of an encrypted image (an encrypted DMG, sparse image or bundle).
};

/// Opens a disc image of any format that detect_image_format() knows. It fails with invalid_argument for an
/// unknown format, for an encrypted image without its password or with a wrong password, and with the errors of
/// the reader of the format.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_disc_image(const std::filesystem::path& file,
                                                                 const ImageOpenOptions& options = {});

/// Tells if an image is encrypted, so that open_disc_image() needs its password.
[[nodiscard]] bool image_needs_password(const std::filesystem::path& file);

/// Opens a plain file of 2048-byte sectors (an ISO file) as one Mode 1 data track in one session.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_iso_image(const std::filesystem::path& file);

/// Writes the 2048-byte user data of the first Mode 1 or Mode 2 track of an image as a plain file (an ISO, Toast or
/// CDR file). The file is written under a temporary name and renamed at the end. The progress gives 0 to 1. It fails
/// with invalid_argument for an image without a data track, with the errors of the image, with io, and with conflict
/// when cancel becomes true.
[[nodiscard]] Result<void> write_user_data_image(const std::filesystem::path& file, DiscImage& image,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// Opens a CUE sheet and its BIN files (BINARY or MOTOROLA, MODE1/2048, MODE1/2352, MODE2/2336, MODE2/2352 and
/// AUDIO). "REM SESSION nn" lines start new sessions, as many programs write them. PREGAP lines make sectors that the
/// files do not hold. WAVE and other audio files fail with unsupported: they need a decoder.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_cue_image(const std::filesystem::path& cue);

}  // namespace dc::fs

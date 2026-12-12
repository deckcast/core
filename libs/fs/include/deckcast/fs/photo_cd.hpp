// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Kodak Photo CD: the Image Pac files (IMGnnnn.PCD), INFO.PCD, OVERVIEW.PCD and the disc.
///
/// A Photo CD is a CD-ROM XA disc (Mode 2 Form 1 sectors) with an ISO 9660 file system. The
/// folder PHOTO_CD holds INFO.PCD (the disc facts), OVERVIEW.PCD (a thumbnail of each picture) and
/// IMAGES/IMGnnnn.PCD (one Image Pac for each picture).
///
/// An Image Pac holds one picture at up to five resolutions, in PhotoYCC: a luma plane (Y) and two
/// chroma planes (C1 and C2) at half the size (4:2:0). Base/16 (192 x 128), Base/4 (384 x 256) and
/// Base (768 x 512) are stored as plain bytes. 4Base (1536 x 1024) and 16Base (3072 x 2048) are
/// stored as Huffman-coded differences to the interpolated lower level. The picture is stored
/// in landscape; a rotation code tells how to turn it for display.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The bytes of one sector of a Photo CD file.
inline constexpr usize kPcdSectorBytes = 2048;

/// The bytes of an Image Pac with Base, Base/4 and Base/16 only.
inline constexpr usize kPcdBasePacBytes = 384 * kPcdSectorBytes;

/// The resolutions of an Image Pac, from the smallest.
enum class PcdLevel : u8 {
    base16,       ///< Base/16: 192 x 128.
    base4,        ///< Base/4: 384 x 256.
    base,         ///< Base: 768 x 512.
    four_base,    ///< 4Base: 1536 x 1024.
    sixteen_base  ///< 16Base: 3072 x 2048.
};

/// Gives the name of a level, for example "16Base".
[[nodiscard]] const char* to_string(PcdLevel level) noexcept;

/// Gives the luma width of a level in pixels.
[[nodiscard]] u32 pcd_width(PcdLevel level) noexcept;

/// Gives the luma height of a level in pixels.
[[nodiscard]] u32 pcd_height(PcdLevel level) noexcept;

/// The facts of an Image Pac, from its information block and its attribute block.
struct ImagePacInfo {
    u8 attributes{0};              ///< The attribute byte.
    u8 rotation{0};                ///< The rotation code, 0 to 3 (see rotate_rgb()).
    PcdLevel top{PcdLevel::base};  ///< The highest level in the file: Base, 4Base or 16Base.
    bool ipe{false};               ///< The file has a 64Base extension (Pro Photo CD), in other files.
    u8 compression_class{0};       ///< The Huffman class, 0 to 3. It does not change the decode.
    u32 four_base_end{0};          ///< The first sector after the 4Base data (the 16Base start).
    u32 sixteen_base_end{0};       ///< The first sector after the 16Base data.
    u8 interleave{1};              ///< 1 for image data only; other values have ADPCM audio.
    u8 version_major{0};           ///< The major specification version, or 0xFF.
    u8 version_minor{0};           ///< The minor specification version, or 0xFF.
    std::optional<s64> scanned;    ///< The scan time, in seconds from 1970-01-01 UTC.
    std::optional<s64> modified;   ///< The last change time, in seconds from 1970-01-01 UTC.
    u8 medium{0xFF};               ///< The film or source: 0 colour negative, 1 reversal, 8 synthetic, and so on.
    std::string product;           ///< The product type text.
    std::string scanner_vendor;    ///< The scanner vendor text.
    std::string scanner_product;   ///< The scanner product text.
    std::string workstation;       ///< The imaging workstation maker text.
};

/// Reads the facts of an Image Pac from its first 3 sectors (or the whole file). It fails with parse
/// when the bytes are too short or the signature "PCD_IPI" is not at byte 2048. An Overview Pac
/// ("PCD_OPA") also fails.
[[nodiscard]] Result<ImagePacInfo> read_image_pac_info(std::span<const u8> pac);

/// One picture in PhotoYCC: a luma plane and two chroma planes, one byte for each sample, row by
/// row. The chroma planes are half the luma size (4:2:0), except at 4Base, where they are a quarter
/// of the luma size (the Base chroma).
struct PcdPlanes {
    u32 width{0};          ///< The luma width.
    u32 height{0};         ///< The luma height.
    u32 chroma_width{0};   ///< The chroma width.
    u32 chroma_height{0};  ///< The chroma height.
    std::vector<u8> y;     ///< The luma plane.
    std::vector<u8> c1;    ///< The blue difference chroma plane.
    std::vector<u8> c2;    ///< The red difference chroma plane.
    usize bad_rows{0};     ///< The coded rows that were missing or did not decode: they have the prediction only.
};

/// Decodes one level of an Image Pac: the whole file must be in pac. It fails with unsupported when
/// the file does not have the level or has ADPCM audio, and with parse when the file is too short or
/// a Huffman table is not valid. Damaged coded rows do not fail: they keep the interpolated lower
/// level, and bad_rows counts them.
[[nodiscard]] Result<PcdPlanes> decode_image_pac(std::span<const u8> pac, PcdLevel level);

/// Doubles the width and the height of a plane with the interpolation of the Image Pac: the even
/// samples are copied, the others are the rounded mean of their neighbours, and the last row and
/// column repeat the edge.
[[nodiscard]] std::vector<u8> pcd_upsample(std::span<const u8> plane, u32 width, u32 height);

/// How decode_rgb() turns PhotoYCC into RGB.
enum class PcdColor : u8 {
    kodak,  ///< Kodak's 24-bit display formula, clipped to 0 to 255. White (Y 182) gives 247.
    srgb,   ///< Scene-referred: linear Rec. 709 RGB, clipped at 1.0, with the sRGB curve.
};

/// An 8-bit RGB picture.
struct PcdRgb {
    u32 width{0};         ///< The width.
    u32 height{0};        ///< The height.
    std::vector<u8> rgb;  ///< 3 bytes for each pixel, row by row.
};

/// Turns PhotoYCC planes into RGB at the luma size. The chroma is interpolated up to the luma size
/// with pcd_upsample(). The picture is not turned.
[[nodiscard]] PcdRgb pcd_to_rgb(const PcdPlanes& planes, PcdColor color = PcdColor::kodak);

/// Turns an RGB picture for display: code 0 does nothing, 1 turns it 90 degrees anticlockwise, 2
/// turns it 180 degrees, and 3 turns it 90 degrees clockwise.
[[nodiscard]] PcdRgb rotate_rgb(const PcdRgb& picture, u8 rotation);

/// One picture of INFO.PCD.
struct PcdInfoImage {
    u32 sector{0};     ///< The logical sector of the Image Pac on the disc.
    u8 attributes{0};  ///< The attribute byte of the Image Pac.
};

/// The facts of INFO.PCD.
struct PcdDiscInfo {
    u8 version_major{0};               ///< The major specification version.
    u8 version_minor{0};               ///< The minor specification version.
    std::string serial;                ///< The disc serial number (12 characters).
    s64 created{0};                    ///< The creation time, in seconds from 1970-01-01 UTC.
    s64 modified{0};                   ///< The last change time, in seconds from 1970-01-01 UTC.
    std::vector<PcdInfoImage> images;  ///< The pictures, in order.
};

/// Reads INFO.PCD. It fails with parse when the signature "PHOTO_CD" is not at the start or the
/// file is shorter than its picture list.
[[nodiscard]] Result<PcdDiscInfo> parse_info_pcd(std::span<const u8> bytes);

/// The facts of OVERVIEW.PCD.
struct PcdOverview {
    std::vector<u8> rotations;  ///< The rotation code of each thumbnail.
};

/// Reads the header of OVERVIEW.PCD. It fails with parse when the signature "PCD_OPA" is not at the
/// start or the file is shorter than its thumbnails.
[[nodiscard]] Result<PcdOverview> parse_overview_pcd(std::span<const u8> bytes);

/// Gives thumbnail index of OVERVIEW.PCD at Base/16 (192 x 128).
[[nodiscard]] Result<PcdPlanes> overview_thumbnail(std::span<const u8> bytes, usize index);

/// A source of 2048-byte blocks from a raw disc image of 2352-byte sectors (a BIN file). Each block
/// is the user data of a sector: bytes 16 to 2063 for Mode 1, and bytes 24 to 2071 for Mode 2 Form 1
/// (the mode byte of the sector header tells). The parent must live longer than the source.
class RawSectorSource final : public BlockSource {
public:
    /// Makes the source on a parent with 2352-byte blocks.
    explicit RawSectorSource(BlockSource& parent) noexcept : parent_(parent) {}

    /// Gives 2048.
    [[nodiscard]] u32 block_size() const noexcept override { return kPcdSectorBytes; }
    /// Gives the number of sectors of the parent.
    [[nodiscard]] u64 block_count() const noexcept override { return parent_.block_count(); }
    /// Reads the raw sectors and copies their user data.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    BlockSource& parent_;
};

/// A Photo CD on an ISO 9660 volume.
struct PhotoCd {
    std::optional<PcdDiscInfo> info;  ///< INFO.PCD, when it can be read.
    std::optional<Entry> overview;    ///< OVERVIEW.PCD, when it exists.
    std::vector<Entry> images;        ///< The Image Pacs of PHOTO_CD/IMAGES, sorted by name.
};

/// Finds the Photo CD files of a volume. The names match without regard to case. It fails with
/// not_found when the volume has no PHOTO_CD/IMAGES folder.
[[nodiscard]] Result<PhotoCd> find_photo_cd(IsoVolume& volume);

/// Reads a whole file of the volume into memory.
[[nodiscard]] Result<std::vector<u8>> read_iso_file(IsoVolume& volume, const Entry& file);

}  // namespace dc::fs

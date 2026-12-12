// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Kodak Photo CD writer: Image Pacs (IMGnnnn.PCD) from pictures, INFO.PCD and OVERVIEW.PCD.
///
/// The writer makes the files that deckcast/fs/photo_cd.hpp reads. A picture becomes PhotoYCC
/// planes at the size of the highest level, then a pyramid of levels (each a rounded 2 x 2 mean of
/// the level above). Base/16, Base/4 and Base are stored as plain bytes. 4Base and 16Base are stored
/// as Huffman-coded residuals to the interpolated lower level. The residuals are chosen from the
/// reconstruction, as a reader makes it, so the reader gives back exactly what the writer saw.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// One code of a Photo CD Huffman table.
struct PcdCode {
    u8 length{0};  ///< The code length in bits, 1 to 16.
    u16 bits{0};   ///< The code, left-aligned in 16 bits (the unused low bits are 0).
    s8 value{0};   ///< The residual that the code stands for.
};

/// A Photo CD Huffman table: 1 to 256 codes.
using PcdHuffmanTable = std::vector<PcdCode>;

/// The four tables of an Image Pac: 4Base luma, 16Base luma, 16Base C1 and 16Base C2.
using PcdTableSet = std::array<PcdHuffmanTable, 4>;

/// Gives the default tables: the tables of a 1993 Kodak sample disc, from the clean-room note. They
/// quantise larger residuals in steps, as Kodak's encoder does, and reach about +-48.
[[nodiscard]] const PcdTableSet& pcd_kodak_tables();

/// Checks a table: 1 to 256 codes, lengths 1 to 16, no unused bits set, prefix-free, distinct
/// values, and no code of only one bits (so that coded data never looks like a sync).
[[nodiscard]] Result<void> check_pcd_table(const PcdHuffmanTable& table);

/// The levels of one picture, from the smallest. The plain levels have luma and chroma. 4Base has
/// luma only (its chroma is the Base chroma). 16Base has luma and chroma at half its size.
struct PcdPyramid {
    std::array<PcdPlanes, 3> plain;    ///< Base/16, Base/4 and Base.
    std::optional<PcdPlanes> four;     ///< 4Base luma (1536 x 1024), when the pac has 4Base.
    std::optional<PcdPlanes> sixteen;  ///< 16Base luma (3072 x 2048) and chroma (1536 x 1024), when the pac has 16Base.
};

/// Makes the levels of a picture from its planes at Base, 4Base or 16Base: each lower level is the
/// rounded 2 x 2 mean of the level above. 4Base chroma must be at half the luma size (768 x 512);
/// it becomes the Base chroma. It fails with invalid_argument for another size.
[[nodiscard]] Result<PcdPyramid> make_pcd_pyramid(const PcdPlanes& planes);

/// The facts and choices of a new Image Pac.
struct ImagePacOptions {
    u8 rotation{0};                       ///< The rotation code, 0 to 3 (see rotate_rgb()).
    std::optional<s64> scanned;           ///< The scan time, in seconds from 1970-01-01 UTC.
    std::optional<s64> modified;          ///< The last change time, in seconds from 1970-01-01 UTC.
    u8 medium{8};                         ///< The source: 8 is a synthetic (digital) picture.
    std::string product{"DECKCAST DUB"};  ///< The product type text, 20 characters at most.
    std::string scanner_vendor;           ///< The scanner vendor text, 20 characters at most.
    std::string scanner_product;          ///< The scanner product text, 16 characters at most.
    std::string workstation{"DECKCAST"};  ///< The imaging workstation maker, 20 characters at most.
    std::optional<PcdTableSet> tables;    ///< The Huffman tables. Nothing uses pcd_kodak_tables().
};

/// The result of an Image Pac encode.
struct ImagePacResult {
    std::vector<u8> bytes;         ///< The file.
    PcdLevel top{PcdLevel::base};  ///< The highest level in the file.
    u8 attributes{0};              ///< The attribute byte, also for INFO.PCD.
};

/// Encodes an Image Pac from the levels of a picture. The highest level is the highest one in the
/// pyramid. It fails with invalid_argument for a bad rotation code, a plane of the wrong size or
/// a bad table.
[[nodiscard]] Result<ImagePacResult> encode_image_pac(const PcdPyramid& pyramid, const ImagePacOptions& options);

/// A picture fitted into the landscape frame of a level.
struct PcdFitted {
    PcdRgb picture;  ///< The stored picture, landscape, at the level size.
    u8 rotation{0};  ///< The rotation code that turns it upright again: 0, or 1 for a portrait picture.
};

/// Fits an upright picture into the frame of a level: a portrait picture is turned 90 degrees
/// clockwise first (rotation code 1). The picture is scaled to fit and keeps its shape; black bars
/// fill the rest of the frame.
[[nodiscard]] PcdFitted fit_pcd_picture(const PcdRgb& upright, PcdLevel level = PcdLevel::sixteen_base);

/// Scales an RGB picture to a new size: an area mean when it gets smaller, and a linear
/// interpolation when it gets larger.
[[nodiscard]] PcdRgb resize_rgb(const PcdRgb& picture, u32 width, u32 height);

/// Turns an RGB picture into PhotoYCC planes with 4:2:0 chroma (the rounded mean of each 2 x 2
/// block). PcdColor::kodak inverts Kodak's display formula, so that pcd_to_rgb() with kodak gives
/// the picture back (up to rounding and the chroma). PcdColor::srgb treats the picture as sRGB and
/// uses the PhotoYCC definition (white at Y 182). The width and the height must be even.
[[nodiscard]] PcdPlanes rgb_to_ycc(const PcdRgb& picture, PcdColor color = PcdColor::kodak);

/// Makes an Image Pac from an upright picture: fit_pcd_picture(), rgb_to_ycc() at the level size,
/// make_pcd_pyramid() and encode_image_pac(). The rotation of the options is replaced by the rotation
/// of the fit. The level must be Base, 4Base or 16Base.
[[nodiscard]] Result<ImagePacResult> make_image_pac(const PcdRgb& upright, const ImagePacOptions& options,
                                                    PcdLevel level = PcdLevel::sixteen_base,
                                                    PcdColor color = PcdColor::kodak);

/// One picture for INFO.PCD.
struct PcdInfoEntry {
    u32 sector{0};     ///< The logical sector of the Image Pac on the disc.
    u8 attributes{0};  ///< The attribute byte of the Image Pac.
};

/// Makes INFO.PCD. The serial is cut or padded to 12 characters. session_end is the first logical
/// sector after the last file of the session; it is written as a BCD address (sector + 150).
[[nodiscard]] std::vector<u8> make_info_pcd(const std::string& serial, s64 created, s64 modified,
                                            std::span<const PcdInfoEntry> images, u32 session_end);

/// Makes OVERVIEW.PCD from the Image Pacs of the disc, in order: the Base/16 sectors and the
/// rotation code of each. It fails with parse when a pac is not an Image Pac.
[[nodiscard]] Result<std::vector<u8>> make_overview_pcd(std::span<const std::vector<u8>> pacs);

/// One Image Pac for a new disc: its size in bytes and a reader for its bytes. The writer reads
/// the first 22 sectors once for OVERVIEW.PCD, then the whole file in order.
struct PcdDiscImage {
    u64 size{0};      ///< The size of the Image Pac in bytes, a multiple of 2048.
    FileReader read;  ///< The bytes of the Image Pac.
};

/// A file that write_photo_cd_disc puts in the CDI folder, for example a CD-i program.
struct PcdCdiFile {
    std::string name;  ///< The ISO 9660 level 1 name, for example "CDI_DCPC.APP".
    u64 size{0};       ///< The number of bytes in the file.
    FileReader read;   ///< Reads the bytes of the file.
};

/// Options for write_photo_cd_disc.
struct PhotoCdDiscOptions {
    std::string serial{"DECKCAST0001"};       ///< The disc serial number in INFO.PCD (12 characters).
    s64 created{0};                           ///< The creation time in INFO.PCD, in seconds since 1970-01-01 UTC.
    std::optional<DateTime> date;             ///< The date of the volume and of each file. Not set means the UTC
                                              ///< date of created.
    std::string label{"PHOTO_CD"};            ///< The volume label.
    std::string system{"CD-RTOS CD-BRIDGE"};  ///< The system identifier of CD-i Bridge discs.
    std::string application;                  ///< The application identifier. A CD-i player starts the
                                              ///< program at this path, for example "CDI/CDI_DCPC.APP".
                                              ///< Empty means none.
    std::vector<PcdCdiFile> cdi_files;        ///< The files in the CDI folder, after the Image Pacs.
};

/// The result of write_photo_cd_disc.
struct PhotoCdDiscResult {
    u64 sectors{0};                    ///< The number of raw sectors that the writer wrote.
    std::vector<PcdInfoEntry> images;  ///< The sector and the attributes of each Image Pac, as INFO.PCD has them.
};

/// Gives the UTC date of a time in seconds since 1970-01-01.
[[nodiscard]] DateTime utc_date(s64 seconds) noexcept;

/// Writes a new single-session Photo CD as raw Mode 2 Form 1 sectors (a BIN file for a CUE sheet
/// with "MODE2/2352") to a sink of 2352-byte blocks, from logical sector 0. The volume is an ISO
/// 9660 level 1 CD-ROM XA volume with PHOTO_CD/INFO.PCD, PHOTO_CD/OVERVIEW.PCD,
/// PHOTO_CD/IMAGES/IMG0001.PCD and the next numbers, and a CDI folder with the files of
/// options.cdi_files. The Image Pacs are on the disc in order, one after the other. A CD-i player
/// can show the disc only if the CDI folder holds a CD-i program and options.application names it.
/// A disc holds at most 9999 pictures.
[[nodiscard]] Result<PhotoCdDiscResult> write_photo_cd_disc(std::span<const PcdDiscImage> images,
                                                            const PhotoCdDiscOptions& options, BlockSink& raw);

}  // namespace dc::fs

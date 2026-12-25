// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Raw CD-ROM sectors (2352 bytes) after ECMA-130: Mode 1, and CD-ROM XA Mode 2 Form 1 and Form 2. The
/// encoder writes the sync, the header, the XA subheader, the EDC and the P and Q parity of the
/// Reed-Solomon product code. Mode2Form1Sink writes the 2048-byte blocks of a builder as raw
/// sectors, so that the builder can make a BIN file for a CUE sheet.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_sink.hpp>

#include <span>
#include <vector>

namespace dc::fs {

/// The size of a raw CD sector in bytes.
inline constexpr u32 kRawSectorBytes = 2352;
/// The user data of a Mode 1 or Mode 2 Form 1 sector in bytes.
inline constexpr u32 kUserSectorBytes = 2048;
/// The user data of a Mode 2 Form 2 sector in bytes.
inline constexpr u32 kForm2SectorBytes = 2324;
/// The first logical sector of a disc is at address 00:02:00 (150 frames).
inline constexpr u32 kSectorAddressOffset = 150;

/// The XA submode bits of a Mode 2 sector.
enum XaSubmode : u8 {
    kXaEndOfRecord = 0x01,  ///< The last sector of a record.
    kXaVideo = 0x02,        ///< Video data.
    kXaAudio = 0x04,        ///< ADPCM audio.
    kXaData = 0x08,         ///< Data.
    kXaTrigger = 0x10,      ///< A trigger for the application.
    kXaForm2 = 0x20,        ///< Form 2 (2324 user bytes, no ECC).
    kXaRealTime = 0x40,     ///< Real-time data.
    kXaEndOfFile = 0x80,    ///< The last sector of a file.
};

/// The 4-byte XA subheader of a Mode 2 sector. The sector holds it two times.
struct XaSubheader {
    u8 file{0};           ///< The file number for interleaved files. 0 for a plain file.
    u8 channel{0};        ///< The channel number.
    u8 submode{kXaData};  ///< The XaSubmode bits.
    u8 coding{0};         ///< The coding information. 0 for data.
};

/// Gives the 32-bit EDC (the CRC of ECMA-130 14.3) of the bytes. The check polynomial is
/// (x^16 + x^15 + x^2 + 1)(x^16 + x^2 + x + 1), with the least significant bit of each byte first.
[[nodiscard]] u32 cd_edc(std::span<const u8> bytes) noexcept;

/// Writes the P and Q parity (bytes 2076 to 2351) of a raw sector from bytes 12 to 2075. A Mode 2
/// sector takes the 4 header bytes as zero; a Mode 1 sector uses them.
void put_cd_parity(std::span<u8, kRawSectorBytes> sector, bool mode2) noexcept;

/// Applies the scrambler of ECMA-130 Annex B to bytes 12 to 2351 of a raw sector. The scrambler is an exclusive-or with
/// a fixed sequence, so a second call gives the first bytes back.
void scramble_cd_sector(std::span<u8, kRawSectorBytes> sector) noexcept;

/// Writes a Mode 1 sector: sync, header with the address of the logical sector, user data, EDC, 8
/// zero bytes and parity.
void encode_mode1_sector(u32 sector, std::span<const u8, kUserSectorBytes> user,
                         std::span<u8, kRawSectorBytes> out) noexcept;

/// Writes a Mode 2 Form 1 sector: sync, header with the address of the logical sector and mode 2,
/// the subheader two times, user data, EDC and parity.
void encode_mode2_form1_sector(u32 sector, const XaSubheader& subheader, std::span<const u8, kUserSectorBytes> user,
                               std::span<u8, kRawSectorBytes> out) noexcept;

/// Writes a Mode 2 Form 2 sector: sync, header with the address of the logical sector and mode 2, the subheader two
/// times, user data and EDC. The submode always gets kXaForm2. MPEG streams and empty gap sectors use this form: it has
/// no parity.
void encode_mode2_form2_sector(u32 sector, const XaSubheader& subheader, std::span<const u8, kForm2SectorBytes> user,
                               std::span<u8, kRawSectorBytes> out) noexcept;

/// The address of a sector as minute, second and frame in BCD, as disc tables hold it.
struct BcdAddress {
    u8 minute{0};  ///< The minute in BCD.
    u8 second{0};  ///< The second in BCD.
    u8 frame{0};   ///< The frame (1/75 s) in BCD.
    /// Compares all fields.
    friend bool operator==(const BcdAddress&, const BcdAddress&) = default;
};

/// Gives a value of 0 to 99 in binary-coded decimal.
[[nodiscard]] constexpr u8 to_bcd(u32 value) noexcept {
    return static_cast<u8>(((value / 10) << 4U) | (value % 10));
}

/// Gives the value of a BCD byte.
[[nodiscard]] constexpr u32 from_bcd(u8 bcd) noexcept {
    return (bcd >> 4U) * 10U + (bcd & 0x0FU);
}

/// Splits a number of frames into minute, second and frame. Add kSectorAddressOffset to a logical sector to get its
/// disc address.
[[nodiscard]] constexpr BcdAddress bcd_address(u32 frames) noexcept {
    return {to_bcd(frames / (60 * 75)), to_bcd(frames / 75 % 60), to_bcd(frames % 75)};
}

/// Gives the number of frames of a BCD address.
[[nodiscard]] constexpr u32 frames_of(const BcdAddress& address) noexcept {
    return (from_bcd(address.minute) * 60 + from_bcd(address.second)) * 75 + from_bcd(address.frame);
}

/// Tells if a raw Mode 1 or Mode 2 Form 1 sector has a correct EDC and correct P and Q parity, or if a Mode 2 Form 2
/// sector has a correct EDC (an EDC of 0 means that it is not used). Other sectors give false.
[[nodiscard]] bool check_cd_sector(std::span<const u8, kRawSectorBytes> sector) noexcept;

/// A sink of 2048-byte blocks that writes Mode 2 Form 1 sectors to a sink of 2352-byte blocks.
/// Block n of this sink is block n of the parent and logical sector first_sector + n of the disc. The blocks in
/// record_ends get the submode "end of record", "data" and "end of file" (0x89); the other blocks get "data" (0x08).
class Mode2Form1Sink final : public BlockSink {
public:
    /// Makes the sink on a parent with 2352-byte blocks. record_ends must be in order.
    Mode2Form1Sink(BlockSink& parent, u32 first_sector, std::vector<u64> record_ends) noexcept;

    /// Gives 2048.
    [[nodiscard]] u32 block_size() const noexcept override { return kUserSectorBytes; }
    /// Encodes the blocks and writes them to the parent.
    Result<void> write(u64 first, std::span<const u8> data) override;

private:
    BlockSink& parent_;
    u32 first_sector_;
    std::vector<u64> record_ends_;
    std::vector<u8> buffer_;
};

}  // namespace dc::fs

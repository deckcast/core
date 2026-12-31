// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The decoder of the digital track of a LaserDisc (ECMA-130 and IEC 60908). The track is the same as the track of a
/// CD: EFM channel bits, frames of 588 bits, the CIRC error correction, and sections of 98 frames with a sub-channel.
///
/// The input is a list of T-values: the lengths between two edges of the signal, in channel bits. A T-value is from 3
/// to 11. ld-decode writes one byte for each T-value in the .efm file.

#include <deckcast/base/types.hpp>

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace dc::analog {

/// The numbers of the errors that the decoder found.
struct EfmStatistics {
    u64 frames{0};        ///< The EFM frames.
    u64 lost_syncs{0};    ///< The frames where the sync pattern was not at its place.
    u64 bad_symbols{0};   ///< The symbols with a pattern that EFM does not have.
    u64 c1_corrected{0};  ///< The C1 blocks that had errors and are correct now.
    u64 c1_failed{0};     ///< The C1 blocks that stay wrong. C2 can correct most of them.
    u64 c2_corrected{0};  ///< The C2 blocks that had errors and are correct now.
    u64 c2_failed{0};     ///< The C2 blocks that stay wrong.
    u64 sections{0};      ///< The sections with 98 frames.
    u64 good_q{0};        ///< The sections with a correct Q sub-channel.
};

/// One EFM frame after the change of 14 channel bits to 8 bits.
struct EfmFrame {
    /// The values of the sub-channel symbol that are not data: they mark the start of a section.
    enum Mark : u16 { kSync0 = 0x100, kSync1 = 0x101, kBad = 0x1FF };
    u16 subcode{kBad};             ///< The sub-channel symbol, or a Mark.
    std::array<u8, 32> symbols{};  ///< The 32 symbols of the CIRC code.
    u32 bad{0};                    ///< Bit n is set when symbol n is not known.
};

/// Finds the frames in the T-values and decodes their symbols.
class EfmFramer {
public:
    /// Gets each frame, in order.
    using Sink = std::function<void(const EfmFrame&)>;

    /// Makes a framer.
    /// @param sink        Gets the frames.
    /// @param statistics  Gets the numbers. It must live longer than the framer.
    EfmFramer(Sink sink, EfmStatistics& statistics);

    /// Decodes T-values. The low four bits of a byte are the T-value. The high four bits can hold a mark of the
    /// decoder that made the file, and are not used.
    void feed(std::span<const u8> t_values);

private:
    /// Decodes one frame from the edges.
    /// @param first  The index of the first edge of the frame in edges_.
    void decode_frame(usize first);

    Sink sink_;
    EfmStatistics& statistics_;
    std::vector<u32> edges_;  // The places of the edges that are not decoded, in channel bits from the first one.
    bool locked_{false};
    u32 missed_{0};  // The frames in a row without a sync pattern.
};

/// The 24 bytes of sound or data of one frame after the error correction, in the order of a CD image: each 16-bit
/// sample has its low byte first.
struct CircBlock {
    std::array<u8, 24> bytes{};
    u32 bad{0};  ///< Bit n is set when byte n is not correct.
};

/// The CIRC error correction. A block comes out kDelay frames after the frame with its first symbol.
class CircDecoder {
public:
    /// The frames between the input and the output of the same data.
    static constexpr u32 kDelay = 111;

    /// Makes a decoder.
    /// @param statistics  Gets the numbers. It must live longer than the decoder.
    explicit CircDecoder(EfmStatistics& statistics) : statistics_(statistics) {}

    /// Decodes one frame. The first kDelay blocks are bad, because their symbols are before the first frame.
    [[nodiscard]] CircBlock decode(const EfmFrame& frame);

private:
    /// A symbol and its state: 0 for good, 1 for doubt and 2 for bad.
    struct Symbol {
        u8 value{0};
        u8 state{2};
    };
    /// The rows of the delay memory. The longest delay is 108 frames.
    static constexpr usize kRows = 128;

    EfmStatistics& statistics_;
    std::array<Symbol, 32> previous_{};
    std::array<std::array<Symbol, 28>, kRows> delay_{};
    std::array<std::array<Symbol, 24>, 3> words_{};
    u64 frame_{0};
};

/// The place on the disc that the Q sub-channel gives.
struct DigitalPosition {
    u8 control{0};    ///< The CONTROL bits. Bit 2 is set for a data track.
    u8 track{0};      ///< The track. 0 is the lead-in and 170 is the lead-out.
    u8 index{0};      ///< The index in the track.
    u32 relative{0};  ///< The time in the track, in 1/75 s.
    u32 absolute{0};  ///< The time from the start of the programme, in 1/75 s.
};

/// One entry of the table of contents in the lead-in.
struct DigitalTocEntry {
    u8 control{0};  ///< The CONTROL bits.
    u8 point{0};    ///< The track, or 160, 161 or 162 for the first track, the last track and the lead-out.
    u8 minute{0};   ///< The minute of the start (or a track number for the points 160 and 161).
    u8 second{0};   ///< The second of the start. For the point 160, the type of the disc.
    u8 frame{0};    ///< The frame of the start.
};

/// Decodes the 12 bytes of a Q sub-channel to a position. An NTSC LaserDisc has ADR 4 where a CD has ADR 1.
/// Gives no value for a wrong CRC, for the lead-in and for other data.
[[nodiscard]] std::optional<DigitalPosition> decode_position(std::span<const u8, 12> q) noexcept;

/// Decodes the 12 bytes of a Q sub-channel of the lead-in to an entry of the table of contents.
[[nodiscard]] std::optional<DigitalTocEntry> decode_toc_entry(std::span<const u8, 12> q) noexcept;

/// The bytes of one section (1/75 s) with the sub-channel of the same place on the disc.
struct DigitalSection {
    std::array<u8, 2352> data{};              ///< The sound samples, or a raw data sector.
    std::array<u8, 2352> bad{};               ///< 1 for each byte that is not correct.
    std::array<u8, 96> subcode{};             ///< The sub-channels P to W: one bit of each channel in a byte.
    std::array<u8, 12> q{};                   ///< The Q sub-channel.
    std::optional<DigitalPosition> position;  ///< The place on the disc, when the Q sub-channel has it.
    std::optional<DigitalTocEntry> toc;       ///< An entry of the table of contents.
    u32 bad_bytes{0};                         ///< The number of bytes that are not correct.
};

/// Decodes the digital track: from T-values to blocks of 24 bytes and to sections.
class DigitalDecoder {
public:
    /// Gets the 24 bytes of each frame. The output has the same number of blocks as the input has frames. A disc
    /// records its sound earlier than the picture by the delay of the decoder, so block n belongs to the picture at
    /// frame n.
    using BlockSink = std::function<void(const CircBlock&)>;
    /// Gets each section, in order.
    using SectionSink = std::function<void(const DigitalSection&)>;

    /// Makes a decoder.
    /// @param blocks    Gets the blocks. Can be empty.
    /// @param sections  Gets the sections. Can be empty.
    explicit DigitalDecoder(BlockSink blocks, SectionSink sections = {});
    DigitalDecoder(const DigitalDecoder&) = delete;
    DigitalDecoder& operator=(const DigitalDecoder&) = delete;

    /// Decodes T-values.
    void feed(std::span<const u8> t_values) { framer_.feed(t_values); }

    /// Gives the numbers of the errors.
    [[nodiscard]] const EfmStatistics& statistics() const noexcept { return statistics_; }

private:
    /// The sub-channel of a section that waits for its data.
    struct PendingSection {
        u64 first_frame{0};
        std::array<u8, 96> subcode{};
    };

    /// Decodes one frame.
    void on_frame(const EfmFrame& frame);
    /// Finds the sections with the marks of the sub-channel.
    void add_subcode(u16 symbol);
    /// Gives a section to the sink.
    void emit(const PendingSection& pending);

    EfmStatistics statistics_;
    CircDecoder circ_;
    BlockSink blocks_;
    SectionSink sections_;
    std::vector<PendingSection> pending_;
    std::vector<CircBlock> history_;  // The last blocks, by the frame number.
    std::array<u16, 98> subcode_{};
    u32 place_{0};  // The place of the next symbol in the section.
    bool aligned_{false};
    u32 bad_marks_{0};  // The sections in a row without a mark.
    u16 last_symbol_{0};
    u64 frame_{0};
    EfmFramer framer_;
};

}  // namespace dc::analog

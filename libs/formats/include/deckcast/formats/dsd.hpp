// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Read and write DSD audio (Direct Stream Digital, the 1-bit audio of SACD) in DSF and DSDIFF files.
///
/// DsdAudio keeps each channel as bytes with the first sample in the high bit (bit 7), as DSDIFF
/// does. The DSF functions change the bit order. DSDIFF files with DST compression give their DST
/// frames, without a decode. See docs/specs/dsd.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::formats {

/// The DSD64 sample rate: 64 times 44.1 kHz.
inline constexpr u32 kDsd64Rate = 2'822'400;

/// The byte of DSD silence: the pattern 01101001, which has a mean of zero.
inline constexpr u8 kDsdSilence = 0x69;

/// DSD audio in memory: one byte vector for each channel.
struct DsdAudio {
    u32 sample_rate{kDsd64Rate};            ///< The rate in samples each second, for example 2822400 for DSD64.
    u64 samples{0};                         ///< The number of 1-bit samples in each channel.
    std::vector<std::vector<u8>> channels;  ///< The bytes of each channel, (samples + 7) / 8 each. Bit 7 is first.
    std::vector<std::string> channel_ids;   ///< The DSDIFF channel IDs, for example "SLFT". Empty for DSF.

    /// Gives the number of channels.
    [[nodiscard]] usize channel_count() const noexcept { return channels.size(); }
};

/// The compression of a DSD file.
enum class DsdCompression {
    none,  ///< Plain DSD.
    dst,   ///< DST, the lossless compression of SACD.
};

/// The facts of a DSD file, from its header.
struct DsdInfo {
    bool dsdiff{false};                                ///< True for DSDIFF, false for DSF.
    DsdCompression compression{DsdCompression::none};  ///< The compression.
    u32 sample_rate{0};                                ///< The rate in samples each second.
    u32 channels{0};                                   ///< The number of channels.
    u64 samples{0};                                    ///< The number of samples in each channel. 0 when DST hides it.
    u32 dsf_channel_type{0};               ///< The DSF channel type: 1 mono, 2 stereo, 6 five channels, 7 5.1.
    bool dsf_msb_first{false};             ///< True when a DSF file puts the first sample in bit 7.
    std::vector<std::string> channel_ids;  ///< The DSDIFF channel IDs.
    u64 data_offset{0};                    ///< The offset of the audio data in the file.
    u64 data_bytes{0};                     ///< The size of the audio data.
    u64 metadata_offset{0};                ///< The offset of the DSF ID3v2 tag, or 0.
    u32 dst_frames{0};                     ///< The number of DST frames, from the DSDIFF FRTE chunk.
};

/// The type of a DSDIFF marker (the MARK chunk of DSDIFF 1.5).
enum class DsdMarkType : u16 {
    track_start = 0,    ///< The start of a track.
    track_stop = 1,     ///< The end of a track, when a pause follows it.
    program_start = 2,  ///< The start of the program (the first track).
    index = 4,          ///< An index point in a track.
};

/// A DSDIFF marker. The position is in DSD samples from the start of the sound data.
struct DsdMarker {
    u64 position{0};                             ///< The position in samples. A marker cannot be before the start.
    DsdMarkType type{DsdMarkType::track_start};  ///< The marker type.
    u16 channel{0};                              ///< The channel: 0 for all channels, else 1 to the channel count.
    u16 flags{0};                                ///< The track flags. Bit 0: the track is muted (TF_Mute).
    std::string text;                            ///< The marker text, for example the track title.
};

/// The edited-master facts of a DSDIFF file: markers, title, artist, the edited master ID and the start time
/// code. An SACD authoring facility needs the markers (the table of contents) and the ID.
struct DsdiffMetadata {
    std::vector<DsdMarker> markers;  ///< The markers, in position order.
    std::string title;               ///< The disc title (DITI chunk). Empty: no chunk.
    std::string artist;              ///< The disc artist (DIAR chunk). Empty: no chunk.
    std::string master_id;           ///< The edited master ID (EMID chunk), unique for each master. Empty: no chunk.
    std::optional<u64> start_time;   ///< The absolute start time in samples (ABSS chunk). Empty: no chunk.

    /// Tells if there is no metadata.
    [[nodiscard]] bool empty() const noexcept {
        return markers.empty() && title.empty() && artist.empty() && master_id.empty() && !start_time;
    }
};

/// Gives the number of DSD samples in one SACD frame (1/75 second): 37632 for DSD64.
[[nodiscard]] constexpr u64 sacd_frame_samples(u32 sample_rate) noexcept {
    return sample_rate / 75U;
}

/// Reads the header of a DSF or DSDIFF file that is in memory, or the start of one. The bytes must
/// hold the header up to the audio data.
[[nodiscard]] Result<DsdInfo> probe_dsd(std::span<const std::byte> bytes);

/// Decodes a DSF file that is in memory.
[[nodiscard]] Result<DsdAudio> decode_dsf(std::span<const std::byte> bytes);

/// Encodes DSD audio as a DSF file in memory, without a tag. 1 to 6 channels.
[[nodiscard]] Result<std::vector<std::byte>> encode_dsf(const DsdAudio& audio);

/// Decodes a DSDIFF file with plain DSD that is in memory. A DST file gives ErrorCode::unsupported:
/// use read_dst_frames.
[[nodiscard]] Result<DsdAudio> decode_dsdiff(std::span<const std::byte> bytes);

/// Encodes DSD audio as a DSDIFF file in memory with plain DSD. The channel IDs come from
/// audio.channel_ids, or from the standard IDs for the channel count. Metadata that is not empty goes into an
/// ABSS chunk and a DIIN chunk, which makes a DSDIFF Edited Master.
[[nodiscard]] Result<std::vector<std::byte>> encode_dsdiff(const DsdAudio& audio, const DsdiffMetadata& metadata = {});

/// Reads the markers, the title, the artist, the edited master ID and the start time of a DSDIFF file (plain
/// DSD or DST). A file without them gives empty metadata.
[[nodiscard]] Result<DsdiffMetadata> read_dsdiff_metadata(std::span<const std::byte> bytes);

/// Gives the DST frames of a DSDIFF file with DST compression, in order, without a decode.
[[nodiscard]] Result<std::vector<std::vector<std::byte>>> read_dst_frames(std::span<const std::byte> bytes);

/// Reads and decodes a DSF or DSDIFF file. The format comes from the first four bytes.
[[nodiscard]] Result<DsdAudio> read_dsd(const std::filesystem::path& file);

/// Encodes and writes a DSF file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_dsf(const std::filesystem::path& file, const DsdAudio& audio);

/// Encodes and writes a DSDIFF file, with optional metadata. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_dsdiff(const std::filesystem::path& file, const DsdAudio& audio,
                                        const DsdiffMetadata& metadata = {});

/// Gives the DSF channel type for a channel count: 1 mono (1), 2 stereo (2), 3 three channels (3), 4 quad (4),
/// 5 five channels (6: front left, front right, centre, left surround, right surround) and 6 5.1 (7). Gives 0 for
/// other counts. Type 5 (four channels with LFE) is not given, because 4 channels give quad.
[[nodiscard]] u32 dsf_channel_type(usize channels) noexcept;

/// The text of the ID3v2.3 tag of a DSF file. An empty field, or a number of 0, is not in the tag.
struct DsfTag {
    std::string title;         ///< The track title (TIT2), UTF-8.
    std::string artist;        ///< The track artist (TPE1), UTF-8.
    std::string album;         ///< The album title (TALB), UTF-8.
    std::string album_artist;  ///< The album artist (TPE2), UTF-8.
    std::string composer;      ///< The composer (TCOM), UTF-8.
    std::string isrc;          ///< The ISRC (TSRC).
    std::string year;          ///< The year (TYER), four digits.
    u32 track{0};              ///< The track number (TRCK).
    u32 track_total{0};        ///< The number of tracks (TRCK "n/total"). Used only with a track number.
    u32 disc{0};               ///< The disc number (TPOS).
    u32 disc_total{0};         ///< The number of discs (TPOS "n/total"). Used only with a disc number.

    /// Tells if the tag has no field.
    [[nodiscard]] bool empty() const noexcept {
        return title.empty() && artist.empty() && album.empty() && album_artist.empty() && composer.empty() &&
               isrc.empty() && year.empty() && track == 0 && disc == 0;
    }
};

/// Encodes an ID3v2.3 tag with text frames. A text that has only code points below U+0100 is ISO-8859-1
/// (encoding 0); other text is UTF-16 with a byte order mark (encoding 1), with surrogate pairs above U+FFFF. The
/// tag has no padding, no unsynchronisation and no extended header. An empty tag gives no bytes.
[[nodiscard]] std::vector<std::byte> encode_id3v23(const DsfTag& tag);

/// The kind of file that a DsdFileWriter writes.
enum class DsdFileKind {
    dsf,         ///< DSF with plain DSD.
    dsdiff,      ///< DSDIFF with plain DSD.
    dsdiff_dst,  ///< DSDIFF with DST frames, as they are given (no encode and no decode).
};

/// The format of the file of a DsdFileWriter.
struct DsdFileFormat {
    DsdFileKind kind{DsdFileKind::dsf};    ///< The kind of file.
    u32 sample_rate{kDsd64Rate};           ///< The DSD rate. For DST, a rate whose SACD frame is whole samples.
    u32 channels{2};                       ///< The number of channels, 1 to 6.
    std::vector<std::string> channel_ids;  ///< The DSDIFF channel IDs. Empty gives the standard IDs.
    std::optional<u64> start_time;         ///< The DSDIFF start time in samples (ABSS chunk). Empty: no chunk.
    DsfTag tag;                            ///< DSF: the ID3v2.3 tag at the end of the file. Empty: no tag.
};

/// Writes a DSF or DSDIFF file part by part, so that a long track does not need to be in memory. The writer
/// writes "<file>.part" and gives the file its name in finish(). A writer that is destroyed before finish()
/// removes the part file.
///
/// DST: the writer puts each DST frame (1/75 s) in its own DSTF chunk, after an FRTE chunk with the frame count
/// and the frame rate 75. It does not encode or decode DST. read_dst_frames() gives the frames back.
class DsdFileWriter {
public:
    /// Checks the format, opens "<file>.part" and writes the header. Gives invalid_argument for a bad format and
    /// io when the file cannot be made.
    [[nodiscard]] static Result<DsdFileWriter> create(const std::filesystem::path& file, DsdFileFormat format);

    /// Removes the part file when finish() did not succeed.
    ~DsdFileWriter();
    /// Takes the open file of another writer.
    DsdFileWriter(DsdFileWriter&& other) noexcept;
    /// Abandons the file of this writer and takes the open file of another writer.
    DsdFileWriter& operator=(DsdFileWriter&& other) noexcept;
    DsdFileWriter(const DsdFileWriter&) = delete;
    DsdFileWriter& operator=(const DsdFileWriter&) = delete;

    /// Adds plain DSD: the same number of bytes for each channel, with the first sample in bit 7. Not for DST.
    [[nodiscard]] Result<void> write(std::span<const std::span<const u8>> channels);

    /// Adds one DST frame. Only for DsdFileKind::dsdiff_dst.
    [[nodiscard]] Result<void> write_dst_frame(std::span<const u8> frame);

    /// Writes the end of the file and the sizes, closes it and gives it its name. The metadata goes into the
    /// DSDIFF file (ABSS comes from the format); a DSF file ignores it, and gets the tag of the format. Markers after
    /// the end give invalid_argument.
    [[nodiscard]] Result<void> finish(const DsdiffMetadata& metadata = {});

    /// Gives the samples of each channel so far.
    [[nodiscard]] u64 samples() const noexcept;

private:
    struct State;
    /// Takes the state of an open file.
    explicit DsdFileWriter(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// Reverses the order of the bits of a byte: DSF puts the first sample in bit 0, DSDIFF in bit 7.
[[nodiscard]] constexpr u8 reverse_bits(u8 b) noexcept {
    b = static_cast<u8>(((b & 0xF0U) >> 4U) | ((b & 0x0FU) << 4U));
    b = static_cast<u8>(((b & 0xCCU) >> 2U) | ((b & 0x33U) << 2U));
    return static_cast<u8>(((b & 0xAAU) >> 1U) | ((b & 0x55U) << 1U));
}

}  // namespace dc::formats

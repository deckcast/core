// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "area_lists.hpp"
#include "sector_bytes.hpp"
#include "text_rules.hpp"

#include <deckcast/base/text.hpp>
#include <deckcast/base/thread_pool.hpp>
#include <deckcast/dsp/dst_encoder.hpp>
#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/image.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace dc::sacd {
namespace {

/// The sectors of the master TOC: SACDMTOC, eight SACDText sectors and SACD_Man.
constexpr u32 kMasterTocSectors = 10;
/// The places of the two copies of the master TOC.
constexpr std::array<u32, 3> kMasterTocCopies{kMasterTocSector, 520, 530};
/// The audio bytes of a plain DSD sector ("3 in 14"): the end of the sector, after a preamble of 32 bytes.
constexpr usize kPlainAudioBytes = 2016;
/// The bytes before the audio in a plain DSD sector: the header, the records and a supplementary data packet.
constexpr usize kPlainPreamble = kImageSector - kPlainAudioBytes;
/// The most packets in an audio sector, and the most frame records.
constexpr usize kMaxSectorRecords = 7;
/// The packet types of an audio sector.
constexpr u32 kAudioPacket = 2;
/// The packet type of supplementary data. The writer has none, so these packets hold zeros.
constexpr u32 kSupplementaryPacket = 3;
/// The packet type of padding.
constexpr u32 kPaddingPacket = 7;
/// The sectors that the writer gives to the sink at one time.
constexpr usize kSinkBatch = 256;
/// The frames that the writer codes at one time.
constexpr usize kFrameBatch = 64;
/// The highest byte rate of a plain DSD area with 3 frames in 14 sectors.
constexpr u32 kPlainByteRate = 716'800;
/// The highest byte rates that the format allows for a DST area: stereo and multi-channel.
constexpr u32 kMaxStereoByteRate = 839'680;
constexpr u32 kMaxMultichannelByteRate = 1'873'920;
/// The sectors of an area TOC that are always there: sector 0, the two track lists and the ISRC and genre list.
constexpr u32 kFixedTocSectors = 5;
/// The first byte of the strings in a master text sector.
constexpr usize kMasterTextStart = 64;
/// The first byte of the area text strings in area TOC sector 0.
constexpr usize kAreaTextStart = 208;

/// Writes a fixed text field: the text padded with spaces, or zeros when the text is empty.
void put_fixed(u8* p, std::string_view text, usize size) noexcept {
    if (text.empty()) {
        return;
    }
    std::memset(p, ' ', size);
    std::memcpy(p, text.data(), std::min(size, text.size()));
}

/// Writes a genre entry: the table, a zero byte and the 16-bit index or code.
void put_genre(u8* p, const Genre& genre) noexcept {
    if (genre.table != GenreTable::none) {
        p[0] = genre.table == GenreTable::general ? 1 : 2;
        put16(p + 2, genre.index);
    }
}

/// Writes a locale entry: the language and the character set.
void put_locale(u8* p, const TextChannel& channel) noexcept {
    if (channel.language.size() == 2) {
        std::memcpy(p, channel.language.data(), 2);
    }
    p[2] = static_cast<u8>(channel.charset);
}

/// Gives the text of the first item of a type in a channel, the phonetic item or the normal item.
std::string_view find_text(const Texts& texts, usize channel, TextType type, bool phonetic) noexcept {
    if (channel >= texts.size()) {
        return {};
    }
    for (const auto& item : texts[channel]) {
        if (item.type == type && item.phonetic == phonetic) {
            return item.text;
        }
    }
    return {};
}

/// Puts zero-terminated strings into a sector and their positions into a table of the sector.
class StringArea {
public:
    /// Uses the sector from byte start to the end of the sector, with the character set of the text.
    StringArea(u8* sector, usize start, CharacterSet charset) noexcept
        : sector_(sector), pos_(start), charset_(charset) {}

    /// Writes the text, if it is not empty, and its position at the field. It fails when the text does not fit.
    Result<void> put(usize field, std::string_view utf8, std::string_view what) {
        if (utf8.empty()) {
            return {};
        }
        auto bytes = encode_sacd_text(utf8, charset_);
        if (!bytes) {
            return fail(bytes.error().code, std::string(what) + ": " + bytes.error().message);
        }
        if (pos_ + bytes.value().size() + terminator_bytes(charset_) > kImageSector) {
            return fail(ErrorCode::invalid_argument, std::string(what) + " does not fit in its sector.");
        }
        put16(sector_ + field, static_cast<u32>(pos_));
        std::memcpy(sector_ + pos_, bytes.value().data(), bytes.value().size());
        pos_ += bytes.value().size() + terminator_bytes(charset_);
        return {};
    }

    /// Gives the next free byte.
    [[nodiscard]] usize end() const noexcept { return pos_; }

private:
    u8* sector_;            ///< The sector.
    usize pos_;             ///< The next free byte.
    CharacterSet charset_;  ///< The character set of the text.
};

/// The first and the last sector of a frame, counted from the first audio sector of the area.
struct FrameSectors {
    u32 first{0};  ///< The sector of the first byte.
    u32 last{0};   ///< The sector of the last byte.
};

/// Puts the frames of an area into audio sectors and gives each full sector to the sink. The two kinds of area (plain
/// DSD and DST) share the queue of sectors and differ in add() and finish().
class SectorPacker {
public:
    /// Writes the sectors of the area to the sink from the first audio sector.
    SectorPacker(fs::BlockSink& sink, u32 first_sector, u32 channels) noexcept
        : sink_(sink), first_sector_(first_sector), channels_(channels) {}
    /// Releases the queue.
    virtual ~SectorPacker() = default;
    SectorPacker(const SectorPacker&) = delete;
    SectorPacker& operator=(const SectorPacker&) = delete;

    /// Adds the next frame of the area, with its time from the start of the area.
    virtual Result<FrameSectors> add(std::span<const u8> frame, u64 time) = 0;
    /// Writes the last sector and gives the number of audio sectors.
    virtual Result<u32> finish() = 0;
    /// Tells if the sectors hold DST frames.
    [[nodiscard]] virtual bool dst() const noexcept = 0;

protected:
    /// Puts a full sector at the end of the queue, and gives the queue to the sink when it is full.
    Result<void> push(const std::array<u8, kImageSector>& sector) {
        queue_.insert(queue_.end(), sector.begin(), sector.end());
        ++count_;
        if (queue_.size() >= kSinkBatch * kImageSector) {
            return flush_queue();
        }
        return {};
    }
    /// Gives the queue to the sink.
    Result<void> flush_queue() {
        if (queue_.empty()) {
            return {};
        }
        const u64 at = u64{first_sector_} + count_ - queue_.size() / kImageSector;
        auto r = sink_.write(at, queue_);
        queue_.clear();
        return r;
    }
    /// Gives the number of sectors pushed.
    [[nodiscard]] u32 count() const noexcept { return count_; }
    /// Gives the channels of the area.
    [[nodiscard]] u32 channels() const noexcept { return channels_; }

private:
    fs::BlockSink& sink_;    ///< The target of the sectors.
    u32 first_sector_;       ///< The first audio sector of the area.
    u32 channels_;           ///< The channels of the area.
    u32 count_{0};           ///< The sectors pushed.
    std::vector<u8> queue_;  ///< The sectors that the sink did not get yet.
};

/// Packs plain stereo DSD frames as "3 in 14": each sector has a preamble of 32 bytes (the header, the packet
/// records, a frame record and a supplementary data packet) and 2016 bytes of the stream of frames. A frame is larger
/// than 2016 bytes, so at most one frame starts in a sector. The last supplementary data packet of each third frame is
/// in the sector after its audio.
class PlainPacker final : public SectorPacker {
public:
    using SectorPacker::SectorPacker;

    /// Copies the frame into the stream and writes each sector that becomes full.
    Result<FrameSectors> add(std::span<const u8> frame, u64 time) override {
        FrameSectors where;
        where.first = count();
        start_ = used_;
        start_time_ = time;
        starts_ = true;
        usize done = 0;
        while (done < frame.size()) {
            const usize n = std::min(kPlainAudioBytes - used_, frame.size() - done);
            std::memcpy(sector_.data() + kPlainPreamble + used_, frame.data() + done, n);
            used_ += n;
            done += n;
            if (used_ == kPlainAudioBytes) {
                if (auto r = write_sector(); !r) {
                    return r.error();
                }
            }
        }
        // A frame that fills its last sector still has a supplementary data packet in the next sector.
        where.last = count();
        return where;
    }

    /// Writes the last sector: the end of the stream, then a dummy frame of one padding packet without a time.
    Result<u32> finish() override {
        start_ = used_;
        used_ = kPlainAudioBytes;
        starts_ = true;
        dummy_ = true;
        if (auto r = write_sector(); !r) {
            return r.error();
        }
        if (auto r = flush_queue(); !r) {
            return r.error();
        }
        return count();
    }

    /// Plain DSD.
    [[nodiscard]] bool dst() const noexcept override { return false; }

private:
    /// Writes the header and the records of the sector, gives it to the queue and starts the next sector.
    Result<void> write_sector() {
        const usize first_part = starts_ ? start_ : used_;
        const usize second_part = starts_ ? used_ - start_ : 0;
        const u32 packets = 1U + (first_part > 0 ? 1U : 0U) + (starts_ ? 1U : 0U);
        const usize head = 1 + 2 * usize{packets} + (starts_ ? 3U : 0U);
        sector_[0] = static_cast<u8>((packets << 5U) | ((starts_ ? 1U : 0U) << 2U));
        usize r = 1;
        put16(sector_.data() + r, (kSupplementaryPacket << 11U) | static_cast<u32>(kPlainPreamble - head));
        r += 2;
        if (first_part > 0) {
            put16(sector_.data() + r, (kAudioPacket << 11U) | static_cast<u32>(first_part));
            r += 2;
        }
        if (starts_) {
            const u32 type = dummy_ ? kPaddingPacket : kAudioPacket;
            put16(sector_.data() + r, 0x8000U | (type << 11U) | static_cast<u32>(second_part));
            r += 2;
            if (dummy_) {
                std::memset(sector_.data() + r, 0xFF, 3);
            } else {
                put_time(sector_.data() + r, start_time_);
            }
        }
        auto pushed = push(sector_);
        sector_.fill(0);
        used_ = 0;
        start_ = 0;
        starts_ = false;
        return pushed;
    }

    std::array<u8, kImageSector> sector_{};  ///< The sector that is being filled.
    usize used_{0};                          ///< The audio bytes in the sector.
    usize start_{0};                         ///< The audio byte where a frame starts in the sector.
    u64 start_time_{0};                      ///< The time of the frame that starts in the sector.
    bool starts_{false};                     ///< A frame starts in the sector.
    bool dummy_{false};                      ///< The frame that starts in the sector is the dummy frame at the end.
};

/// Packs DST frames back to back. The first packet of a frame has the frame-start bit and a frame record of 4 bytes
/// with the number of sectors of the frame. Each later sector of the frame holds one packet of it. A frame can start
/// in the last sector of the frame before it. Zero bytes fill a sector that has no space for more audio.
class DstPacker final : public SectorPacker {
public:
    using SectorPacker::SectorPacker;

    /// Places the frame: its first part in the open sector, if there is space, and the rest in new sectors.
    Result<FrameSectors> add(std::span<const u8> frame, u64 time) override {
        if (frame.empty()) {
            return fail(ErrorCode::internal, "The DST coder gave an empty frame.");
        }
        if (frame.size() > usize{channels()} * kFrameBytes + 1) {
            return fail(ErrorCode::invalid_argument, "A DST frame is larger than the plain DSD frame and one byte.");
        }
        constexpr usize kRecords = 2 + 4;  // A packet record and a frame record.
        if (open_ && (words_.size() + 1 > kMaxSectorRecords || records_.size() + 1 > kMaxSectorRecords ||
                      used() + kRecords >= kImageSector)) {
            if (auto r = close_sector(); !r) {
                return r.error();
            }
        }
        open_ = true;
        const usize first = std::min(frame.size(), kImageSector - used() - kRecords);
        const usize rest = frame.size() - first;
        constexpr usize kContinue = kImageSector - 1 - 2;
        const usize sectors = 1 + (rest + kContinue - 1) / kContinue;
        FrameSectors where;
        where.first = count();
        records_.push_back({time, static_cast<u32>(sectors)});
        add_packet(true, frame.first(first));
        usize done = first;
        while (done < frame.size()) {
            if (auto r = close_sector(); !r) {
                return r.error();
            }
            open_ = true;
            const usize n = std::min(kContinue, frame.size() - done);
            add_packet(false, frame.subspan(done, n));
            done += n;
        }
        where.last = count();
        if (used() == kImageSector) {
            if (auto r = close_sector(); !r) {
                return r.error();
            }
        }
        return where;
    }

    /// Writes the open sector.
    Result<u32> finish() override {
        if (open_) {
            if (auto r = close_sector(); !r) {
                return r.error();
            }
        }
        if (auto r = flush_queue(); !r) {
            return r.error();
        }
        return count();
    }

    /// DST frames.
    [[nodiscard]] bool dst() const noexcept override { return true; }

private:
    /// A frame record of a DST sector.
    struct Record {
        u64 time{0};     ///< The time of the frame.
        u32 sectors{0};  ///< The sectors of the frame.
    };

    /// Gives the bytes that the open sector uses.
    [[nodiscard]] usize used() const noexcept { return 1 + 2 * words_.size() + 4 * records_.size() + data_.size(); }

    /// Adds an audio packet with its bytes.
    void add_packet(bool start, std::span<const u8> bytes) {
        words_.push_back((start ? 0x8000U : 0U) | (kAudioPacket << 11U) | static_cast<u32>(bytes.size()));
        data_.insert(data_.end(), bytes.begin(), bytes.end());
    }

    /// Writes the open sector, with zero bytes after its packets, and gives it to the queue.
    Result<void> close_sector() {
        std::array<u8, kImageSector> s{};
        s[0] = static_cast<u8>((words_.size() << 5U) | (records_.size() << 2U) | 1U);
        usize p = 1;
        for (const u32 w : words_) {
            put16(s.data() + p, w);
            p += 2;
        }
        const u8 channel_bits = channels() == 6 ? 2 : (channels() == 5 ? 1 : 0);
        for (const auto& rec : records_) {
            put_time(s.data() + p, rec.time);
            s[p + 3] = static_cast<u8>(((rec.sectors & 0x1FU) << 2U) | channel_bits);
            p += 4;
        }
        std::memcpy(s.data() + p, data_.data(), data_.size());
        words_.clear();
        records_.clear();
        data_.clear();
        open_ = false;
        return push(s);
    }

    std::vector<u32> words_;       ///< The packet records of the open sector.
    std::vector<Record> records_;  ///< The frame records of the open sector.
    std::vector<u8> data_;         ///< The packet data of the open sector.
    bool open_{false};             ///< A sector is open.
};

/// Gives the code of the loudspeaker setup of an area: 0 stereo, 3 five channels, 4 five channels and LFE.
u8 speaker_code(AreaKind kind) noexcept {
    switch (kind) {
        case AreaKind::stereo:
        case AreaKind::stereo_extra: return 0;
        case AreaKind::five: return 3;
        case AreaKind::six: return 4;
    }
    return 0;
}

/// Gives the mute flags of a track: a bit for each channel group of the area that has no audio in the track. Bit 3 is
/// LF and RF, bit 4 LS and RS, bit 5 C and bit 6 LFE.
u8 mute_flags(const ChannelGroups& groups, AreaKind kind) noexcept {
    const ChannelGroups all = area_groups(kind);
    return static_cast<u8>((all.front && !groups.front ? 0x08U : 0U) | (all.surround && !groups.surround ? 0x10U : 0U) |
                           (all.center && !groups.center ? 0x20U : 0U) | (all.lfe && !groups.lfe ? 0x40U : 0U));
}

/// Gives the channels that a set of mute flags mutes, as a bit for each channel. The channels are L, R, C, then LFE
/// in an area of 6 channels, then LS and RS.
u32 muted_channels(u8 flags, u32 channels) noexcept {
    const u32 surround = channels - 2;
    return ((flags & 0x08U) != 0 ? 0x03U : 0U) | ((flags & 0x10U) != 0 ? 0x03U << surround : 0U) |
           ((flags & 0x20U) != 0 ? 0x04U : 0U) | ((flags & 0x40U) != 0 ? 0x08U : 0U);
}

/// Codes the frames of an area. The two kinds call the coder of the caller, or use the DST encoder of dc_dsp.
class FrameCoder {
public:
    /// Makes a coder.
    FrameCoder() = default;
    /// Releases the coder.
    virtual ~FrameCoder() = default;
    FrameCoder(const FrameCoder&) = delete;
    FrameCoder& operator=(const FrameCoder&) = delete;

    /// Codes plain frames of size bytes that follow each other in frames, and gives one coded frame for each.
    virtual Result<std::vector<std::vector<u8>>> code(std::span<const u8> frames, usize size) = 0;
};

/// Gives each frame to the coder of the caller, one after the other.
class CallbackCoder final : public FrameCoder {
public:
    /// Uses the function of the caller for an area with a number of channels.
    CallbackCoder(const FrameCoderFn& coder, u32 channels) : coder_(coder), channels_(channels) {}

    /// Calls the function for each frame.
    Result<std::vector<std::vector<u8>>> code(std::span<const u8> frames, usize size) override {
        std::vector<std::vector<u8>> out;
        for (usize at = 0; at < frames.size(); at += size) {
            auto coded = coder_(frames.subspan(at, size), channels_);
            if (!coded) {
                return coded.error();
            }
            out.push_back(std::move(coded.value()));
        }
        return out;
    }

private:
    const FrameCoderFn& coder_;  ///< The function of the caller.
    u32 channels_;               ///< The channels of the area.
};

/// Codes the frames with DST encoders on all the processors. The frames have no link to each other, so the result is
/// the same for each number of threads.
class DstCoder final : public FrameCoder {
public:
    /// Makes one encoder for each thread.
    explicit DstCoder(u32 channels) {
        for (usize i = 0; i < pool_.thread_count(); ++i) {
            encoders_.push_back(std::make_unique<dsp::DstEncoder>(channels));
        }
    }

    /// Gives each encoder a part of the frames and waits for all the parts.
    Result<std::vector<std::vector<u8>>> code(std::span<const u8> frames, usize size) override {
        const usize count = frames.size() / size;
        const usize workers = encoders_.size();
        std::vector<std::vector<u8>> out(count);
        std::vector<std::future<Result<void>>> jobs;
        for (usize w = 0; w < std::min(workers, count); ++w) {
            jobs.push_back(pool_.submit([&, w]() -> Result<void> {
                /// Codes each frame whose number is w plus a multiple of the number of encoders.
                for (usize f = w; f < count; f += workers) {
                    auto coded = encoders_[w]->encode(frames.subspan(f * size, size));
                    if (!coded) {
                        return coded.error();
                    }
                    out[f] = std::move(coded.value());
                }
                return {};
            }));
        }
        // All the jobs must end before the frames and the results go away.
        pool_.wait_idle();
        Result<void> all;
        for (auto& job : jobs) {
            if (auto r = job.get(); !r) {
                all = r;
            }
        }
        if (!all) {
            return all.error();
        }
        return out;
    }

private:
    std::vector<std::unique_ptr<dsp::DstEncoder>> encoders_;  ///< The encoder of each thread.
    ThreadPool pool_;                                         ///< The threads. They stop before the encoders go away.
};

/// The facts of an area that its TOC needs after the audio is written.
struct AreaLayout {
    const Area* area{nullptr};              ///< The area.
    bool multichannel{false};               ///< The area is the multi-channel area.
    u32 toc{0};                             ///< The first sector of TOC-1.
    u32 toc_sectors{0};                     ///< The sectors of one TOC.
    u32 first_audio{0};                     ///< The first audio sector.
    u32 audio_sectors{0};                   ///< The audio sectors.
    bool dst{false};                        ///< The audio is DST.
    std::vector<u8> text;                   ///< The track text, or empty.
    std::vector<u8> indexes;                ///< The index list, or empty.
    std::vector<u32> frame_starts;          ///< The sector where each frame starts. Empty for plain DSD.
    std::vector<FrameSectors> track_spans;  ///< The first sector of the first frame and the last sector of the last
                                            ///< frame of each track.

    /// Gives the first sector of the access list in the TOC.
    [[nodiscard]] static u32 access_at() noexcept { return kFixedTocSectors; }
    /// Gives the first sector of the track text in the TOC.
    [[nodiscard]] u32 text_at() const noexcept { return access_at() + (dst ? kAccessListSectors : 0); }
    /// Gives the first sector of the index list in the TOC.
    [[nodiscard]] u32 indexes_at() const noexcept { return text_at() + static_cast<u32>(sectors_for(text.size())); }
};

/// Builds the area TOC and the master TOC, and renders the audio, for one disc.
class ImageWriter {
public:
    /// Keeps the inputs. They must live longer than the writer.
    ImageWriter(const Project& project, const Disc& disc, const ClipReadFn& read, fs::BlockSink& sink,
                const ImageOptions& options, const RenderProgressFn& progress, const std::atomic<bool>* cancel)
        : project_(project),
          disc_(disc),
          read_(read),
          sink_(sink),
          options_(options),
          progress_(progress),
          cancel_(cancel) {}

    /// Writes the image and gives the report.
    Result<ImageReport> run() {
        if (sink_.block_size() != kImageSector) {
            return fail(ErrorCode::invalid_argument, "The sink of an SACD image must have 2048-byte blocks.");
        }
        CheckOptions check;
        check.disc = disc_.id;
        check.files = false;
        for (const auto& issue : check_project(project_, check)) {
            if (issue.severity == Severity::error) {
                return fail(ErrorCode::invalid_argument, issue.message);
            }
        }
        if (!disc_.stereo && !disc_.multichannel) {
            return fail(ErrorCode::invalid_argument, "The disc has no audio area.");
        }
        total_frames_ = (disc_.stereo ? area_length(*disc_.stereo) : 0) +
                        (disc_.multichannel ? area_length(*disc_.multichannel) : 0);
        if (auto r = write_zeros(0, kMasterTocSector); !r) {
            return r.error();
        }
        u32 next = kFirstAreaSector;
        std::optional<AreaLayout> stereo;
        std::optional<AreaLayout> multi;
        if (disc_.stereo) {
            auto r = write_area(*disc_.stereo, false, next, report_.stereo);
            if (!r) {
                return r.error();
            }
            stereo = std::move(r.value());
            next = stereo->first_audio + stereo->audio_sectors + stereo->toc_sectors;
        }
        if (disc_.multichannel) {
            auto r = write_area(*disc_.multichannel, true, next, report_.multichannel);
            if (!r) {
                return r.error();
            }
            multi = std::move(r.value());
            next = multi->first_audio + multi->audio_sectors + multi->toc_sectors;
        }
        if (auto r = write_master_toc(stereo ? &*stereo : nullptr, multi ? &*multi : nullptr); !r) {
            return r.error();
        }
        report_.sectors = next;
        return report_;
    }

private:
    /// Writes zero sectors from first, count sectors.
    Result<void> write_zeros(u32 first, u32 count) {
        const std::vector<u8> zeros(usize{count} * kImageSector, 0);
        return sink_.write(first, zeros);
    }

    /// Gives the number of text channels.
    [[nodiscard]] usize channel_count() const noexcept { return std::min(project_.channels.size(), kMaxTextChannels); }

    /// Gives the coder of an area, or no coder for plain DSD. A multi-channel area must be DST.
    [[nodiscard]] std::unique_ptr<FrameCoder> make_coder(bool multichannel, u32 channels) const {
        const FrameCoderFn& own = multichannel ? options_.multichannel_dst : options_.stereo_dst;
        if (own) {
            return std::make_unique<CallbackCoder>(own, channels);
        }
        if (multichannel || options_.encode_stereo) {
            return std::make_unique<DstCoder>(channels);
        }
        return nullptr;
    }

    /// Renders the audio of the area, codes it and gives it to the packer. It keeps the sectors of each frame and
    /// track in the layout, and gives the report of the render.
    Result<RenderReport> write_audio(AreaLayout& layout, FrameCoder* coder, SectorPacker& packer, u64& coded_bytes) {
        const Area& area = *layout.area;
        const u32 channels = area_channels(area.kind);
        const usize size = usize{channels} * kFrameBytes;
        usize next_start = 0;
        usize next_end = 0;
        u64 time = 0;
        std::vector<u8> batch(kFrameBatch * size);
        const auto place = [&](std::span<const u8> frame) -> Result<void> {
            /// Packs one frame, and keeps its sectors for the lists of the TOC.
            coded_bytes += frame.size();
            auto where = packer.add(frame, time);
            if (!where) {
                return where.error();
            }
            if (layout.dst) {
                layout.frame_starts.push_back(layout.first_audio + where.value().first);
            }
            while (next_start < area.tracks.size() && area.tracks[next_start].start <= time) {
                layout.track_spans[next_start++].first = where.value().first;
            }
            ++time;
            while (next_end < area.tracks.size() &&
                   area.tracks[next_end].start + area.tracks[next_end].length <= time) {
                layout.track_spans[next_end++].last = where.value().last;
            }
            return {};
        };
        const auto sink = [&](std::span<const std::vector<u8>> bytes) -> Result<void> {
            /// Interleaves the frames of the clip in batches, codes them and places them.
            const usize frames = bytes.empty() ? 0 : bytes[0].size() / kFrameBytes;
            for (usize done = 0; done < frames; done += kFrameBatch) {
                if (cancel_ != nullptr && cancel_->load()) {
                    return fail(ErrorCode::conflict, "The job was cancelled.");
                }
                const usize count = std::min(kFrameBatch, frames - done);
                for (usize f = 0; f < count; ++f) {
                    interleave(area, bytes, done + f, time + f, std::span(batch).subspan(f * size, size));
                }
                const std::span<const u8> plain = std::span<const u8>(batch).first(count * size);
                std::vector<std::vector<u8>> coded;
                if (coder != nullptr) {
                    auto r = coder->code(plain, size);
                    if (!r) {
                        return r.error();
                    }
                    coded = std::move(r.value());
                }
                for (usize f = 0; f < count; ++f) {
                    if (auto r =
                            place(coder != nullptr ? std::span<const u8>(coded[f]) : plain.subspan(f * size, size));
                        !r) {
                        return r;
                    }
                }
            }
            return {};
        };
        const u64 done_before = frames_done_;
        const RenderProgressFn progress = [&](u64 done, u64) {
            /// Gives the progress of all areas.
            frames_done_ = done_before + done;
            if (progress_) {
                progress_(frames_done_, total_frames_);
            }
        };
        return render_area(area, read_, sink, progress, cancel_);
    }

    /// Puts frame f of a clip into out, interleaved by channel. time is the time of the frame in the area. The
    /// channels that its track does not have get DSD silence.
    static void interleave(const Area& area, std::span<const std::vector<u8>> bytes, usize f, u64 time,
                           std::span<u8> out) {
        const auto channels = static_cast<u32>(bytes.size());
        // The first track that ends after the frame.
        const auto track = std::partition_point(area.tracks.begin(), area.tracks.end(), [&](const Track& t) {
            /// Tells if a track ends before the frame.
            return t.start + t.length <= time;
        });
        const bool inside = track != area.tracks.end() && track->start <= time;
        const u32 muted = inside ? muted_channels(mute_flags(track->groups, area.kind), channels) : 0;
        for (usize c = 0; c < channels; ++c) {
            const u8* in = bytes[c].data() + f * kFrameBytes;
            u8* to = out.data() + c;
            if ((muted >> c & 1U) != 0) {
                for (usize k = 0; k < kFrameBytes; ++k) {
                    to[k * channels] = formats::kDsdSilence;
                }
                continue;
            }
            for (usize k = 0; k < kFrameBytes; ++k) {
                to[k * channels] = in[k];
            }
        }
    }

    /// Renders the area into audio sectors after its TOC-1, then writes TOC-1 and TOC-2.
    Result<AreaLayout> write_area(const Area& area, bool multichannel, u32 toc, ImageAreaReport& report) {
        AreaLayout layout;
        layout.area = &area;
        layout.multichannel = multichannel;
        layout.toc = toc;
        layout.track_spans.resize(area.tracks.size());
        const u32 channels = area_channels(area.kind);
        const std::unique_ptr<FrameCoder> coder = make_coder(multichannel, channels);
        layout.dst = coder != nullptr;
        // The lists come first, because their size sets the first audio sector.
        auto text = build_track_text(std::span(project_.channels).first(channel_count()), area);
        if (!text) {
            return text.error();
        }
        auto indexes = build_index_list(area);
        if (!indexes) {
            return indexes.error();
        }
        layout.text = std::move(text.value());
        layout.indexes = std::move(indexes.value());
        layout.toc_sectors = layout.indexes_at() + static_cast<u32>(sectors_for(layout.indexes.size()));
        layout.first_audio = toc + layout.toc_sectors;
        std::unique_ptr<SectorPacker> packer;
        if (layout.dst) {
            packer = std::make_unique<DstPacker>(sink_, layout.first_audio, channels);
        } else {
            packer = std::make_unique<PlainPacker>(sink_, layout.first_audio, channels);
        }
        auto render = write_audio(layout, coder.get(), *packer, report.frame_bytes);
        if (!render) {
            return render.error();
        }
        auto sectors = packer->finish();
        if (!sectors) {
            return sectors.error();
        }
        if (render.value().frames == 0) {
            return fail(ErrorCode::invalid_argument, "An area of the disc has no audio.");
        }
        layout.audio_sectors = sectors.value();
        report.max_byte_rate = layout.dst ? dst_byte_rate(layout.frame_starts) : kPlainByteRate;
        report.over_byte_rate = report.max_byte_rate > (multichannel ? kMaxMultichannelByteRate : kMaxStereoByteRate);
        auto toc_bytes = build_area_toc(layout, report.max_byte_rate);
        if (!toc_bytes) {
            return toc_bytes.error();
        }
        if (auto r = sink_.write(layout.toc, toc_bytes.value()); !r) {
            return r.error();
        }
        if (auto r = sink_.write(u64{layout.first_audio} + layout.audio_sectors, toc_bytes.value()); !r) {
            return r.error();
        }
        report.present = true;
        report.dst = layout.dst;
        report.toc_sector = layout.toc;
        report.toc_sectors = layout.toc_sectors;
        report.first_audio = layout.first_audio;
        report.last_audio = layout.first_audio + layout.audio_sectors - 1;
        report.render = render.value();
        return layout;
    }

    /// Builds the sectors of an area TOC: sector 0, the two track lists, the ISRC and genre list, and the access list,
    /// the track text and the index list when the area has them.
    Result<std::vector<u8>> build_area_toc(const AreaLayout& layout, u32 byte_rate) const {
        std::vector<u8> toc(usize{layout.toc_sectors} * kImageSector, 0);
        const auto sector = [&](usize i) {
            /// Gives sector i of the TOC.
            return toc.data() + i * kImageSector;
        };
        if (auto r = put_area_facts(sector(0), layout, byte_rate); !r) {
            return r.error();
        }
        put_track_lists(sector(1), sector(2), sector(3), layout);
        const auto put_list = [&](usize field, u32 at, const std::vector<u8>& list) {
            /// Copies a list to its first sector and writes the pointer to it.
            if (!list.empty()) {
                put16(sector(0) + field, at);
                std::memcpy(sector(at), list.data(), list.size());
            }
        };
        put_list(128, layout.text_at(), layout.text);
        put_list(130, layout.indexes_at(), layout.indexes);
        if (layout.dst) {
            const u32 last = layout.first_audio + layout.audio_sectors - 1;
            put_list(132, AreaLayout::access_at(), build_access_list(layout.frame_starts, last));
        }
        return toc;
    }

    /// Writes sector 0 of an area TOC: the facts of the area and its text in each channel. The pointers to the lists
    /// stay zero.
    Result<void> put_area_facts(u8* a, const AreaLayout& layout, u32 byte_rate) const {
        const Area& area = *layout.area;
        const u32 channels = area_channels(area.kind);
        put_signature(a, layout.multichannel ? "MULCHTOC" : "TWOCHTOC");
        a[8] = 1;
        a[9] = 20;
        put16(a + 10, layout.toc_sectors);
        put32(a + 16, byte_rate);
        a[20] = 4;
        a[21] = layout.dst ? 0 : 2;
        a[32] = static_cast<u8>(channels);
        a[33] = speaker_code(area.kind);
        // The most channels of a track, and the channel groups that no track has.
        u8 muted = 0xFF;
        for (const Track& t : area.tracks) {
            const u8 flags = mute_flags(t.groups, area.kind);
            const auto silent = static_cast<u32>(std::popcount(muted_channels(flags, channels)));
            a[34] = std::max(a[34], static_cast<u8>(channels - silent));
            muted = static_cast<u8>(muted & flags);
        }
        a[35] = static_cast<u8>(muted >> 2U);
        put_time(a + 64, area_length(area));
        a[68] = static_cast<u8>(std::min<u32>(disc_.track_offset, 255));
        a[69] = static_cast<u8>(area.tracks.size());
        put32(a + 72, layout.first_audio);
        put32(a + 76, layout.first_audio + layout.audio_sectors - 1);
        a[80] = static_cast<u8>(channel_count());
        usize text_at = kAreaTextStart;
        for (usize c = 0; c < channel_count(); ++c) {
            put_locale(a + 88 + 4 * c, project_.channels[c]);
            StringArea strings(a, text_at, project_.channels[c].charset);
            usize field = 144 + 8 * c;
            for (const bool phonetic : {false, true}) {
                for (const TextType type : {TextType::title, TextType::extra}) {
                    if (auto r = strings.put(field, find_text(area.texts, c, type, phonetic), "The area text"); !r) {
                        return r;
                    }
                    field += 2;
                }
            }
            text_at = strings.end();
        }
        return {};
    }

    /// Writes the lists of the track sectors (trl1) and times (trl2) and the 2 sectors of ISRCs and genres (igl).
    static void put_track_lists(u8* trl1, u8* trl2, u8* igl, const AreaLayout& layout) {
        put_signature(trl1, "SACDTRL1");
        put_signature(trl2, "SACDTRL2");
        put_signature(igl, "SACD_IGL");
        const Area& area = *layout.area;
        for (usize i = 0; i < area.tracks.size(); ++i) {
            const Track& t = area.tracks[i];
            if (t.isrc.size() == 12) {
                std::memcpy(igl + 8 + 12 * i, t.isrc.data(), 12);
            }
            put_genre(igl + 3072 + 4 * i, t.genre);
            const FrameSectors span = layout.track_spans[i];
            put32(trl1 + 8 + 4 * i, layout.first_audio + span.first);
            put32(trl1 + 1028 + 4 * i, span.last - span.first + 1);
            put_time(trl2 + 8 + 4 * i, t.start);
            put_time(trl2 + 1028 + 4 * i, t.length);
            const u32 has_indexes = t.indexes.empty() ? 0U : 0x80U;
            trl2[1031 + 4 * i] = static_cast<u8>(has_indexes | mute_flags(t.groups, area.kind));
        }
    }

    /// Writes the master TOC, its eight text sectors and the manufacturer sector at 510, 520 and 530.
    Result<void> write_master_toc(const AreaLayout* stereo, const AreaLayout* multi) const {
        std::vector<u8> toc(usize{kMasterTocSectors} * kImageSector, 0);
        u8* m = toc.data();
        put_signature(m, "SACDMTOC");
        m[8] = 1;
        m[9] = 20;
        put16(m + 16, project_.set_size);
        put16(m + 18, disc_.number);
        put_fixed(m + 24, project_.catalog, 16);
        put_genre(m + 40, project_.genre);
        if (stereo != nullptr) {
            put32(m + 64, stereo->toc);
            put32(m + 68, stereo->first_audio + stereo->audio_sectors);
            put16(m + 84, stereo->toc_sectors);
        }
        if (multi != nullptr) {
            put32(m + 72, multi->toc);
            put32(m + 76, multi->first_audio + multi->audio_sectors);
            put16(m + 86, multi->toc_sectors);
        }
        m[80] = disc_.type == DiscType::hybrid ? 0x80 : 0;
        put_fixed(m + 88, disc_.catalog, 16);
        put_genre(m + 104, disc_.genre);
        const Date& date = disc_.date.year != 0 ? disc_.date : project_.date;
        put16(m + 120, date.year);
        m[122] = date.month;
        m[123] = date.day;
        m[128] = static_cast<u8>(channel_count());
        for (usize c = 0; c < channel_count(); ++c) {
            put_locale(m + 136 + 4 * c, project_.channels[c]);
        }
        for (usize c = 0; c < kMaxTextChannels; ++c) {
            u8* t = toc.data() + (1 + c) * kImageSector;
            put_signature(t, "SACDText");
            if (c >= channel_count()) {
                continue;
            }
            StringArea strings(t, kMasterTextStart, project_.channels[c].charset);
            const std::array<TextType, 4> kinds{TextType::title, TextType::performer, TextType::message,
                                                TextType::extra};
            for (usize phonetic = 0; phonetic < 2; ++phonetic) {
                for (usize k = 0; k < kinds.size(); ++k) {
                    const usize field = 16 + 2 * (phonetic * 4 + k);
                    if (auto r =
                            strings.put(field, find_text(project_.texts, c, kinds[k], phonetic == 1), "The album text");
                        !r) {
                        return r;
                    }
                    if (auto r = strings.put(field + 16, find_text(disc_.texts, c, kinds[k], phonetic == 1),
                                             "The disc text");
                        !r) {
                        return r;
                    }
                }
            }
        }
        put_signature(toc.data() + 9 * kImageSector, "SACD_Man");
        for (const u32 at : kMasterTocCopies) {
            if (auto r = sink_.write(at, toc); !r) {
                return r;
            }
        }
        return {};
    }

    const Project& project_;            ///< The project.
    const Disc& disc_;                  ///< The disc.
    const ClipReadFn& read_;            ///< Reads the clips.
    fs::BlockSink& sink_;               ///< The target of the image.
    const ImageOptions& options_;       ///< The coders of the areas.
    const RenderProgressFn& progress_;  ///< Gets the progress.
    const std::atomic<bool>* cancel_;   ///< Stops the job when it becomes true.
    ImageReport report_;                ///< The report.
    u64 total_frames_{0};               ///< The frames of all areas.
    u64 frames_done_{0};                ///< The frames rendered.
};

}  // namespace

/// Writes the image of the disc through the image writer.
Result<ImageReport> write_sacd_image(const Project& project, const Disc& disc, const ClipReadFn& read,
                                     fs::BlockSink& sink, const ImageOptions& options, const RenderProgressFn& progress,
                                     const std::atomic<bool>* cancel) {
    return ImageWriter(project, disc, read, sink, options, progress, cancel).run();
}

/// Changes each code point of the text to one byte of the character set, or fails.
Result<std::string> encode_sacd_text(std::string_view utf8, CharacterSet charset) {
    if (charset == CharacterSet::none) {
        return fail(ErrorCode::invalid_argument, "The text channel has no character set.");
    }
    u32 limit = 0xFF;
    if (charset != CharacterSet::latin1 && charset != CharacterSet::latin1_escape) {
        limit = 0x7F;
    }
    std::string out;
    out.reserve(utf8.size());
    usize i = 0;
    while (i < utf8.size()) {
        const u32 cp = text::next_code_point(utf8, i);
        if (is_bad_control(cp, charset)) {
            return fail(ErrorCode::unsupported, "\"" + std::string(utf8) + "\" has a control character.");
        }
        if (cp > limit) {
            const bool asian = limit == 0x7F && charset != CharacterSet::ascii;
            return fail(
                ErrorCode::unsupported,
                asian ? "\"" + std::string(utf8) + "\" is not ASCII; core cannot write the Asian character sets yet."
                      : "\"" + std::string(utf8) + "\" has a character that the character set cannot hold.");
        }
        out.push_back(static_cast<char>(static_cast<u8>(cp)));
    }
    return out;
}

}  // namespace dc::sacd

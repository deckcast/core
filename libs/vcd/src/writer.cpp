// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/vcd/writer.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace dc::vcd {

using fs::kForm2SectorBytes;
using fs::kRawSectorBytes;
using fs::kUserSectorBytes;

namespace {

// The fixed sectors of track 1.
constexpr u32 kInfoSector = 150;
constexpr u32 kEntriesSector = 151;
constexpr u32 kLotSector = 152;
constexpr u32 kPsdSector = 184;
constexpr u32 kSegmentsSector = 225;
constexpr u32 kSegmentsAlign = 75;
constexpr u32 kLeastDataSectors = 300;
constexpr u32 kTableSectors = 150;  ///< The volume descriptors and the folders end before this sector.

/// The empty sectors before INDEX 01 of each MPEG track, and after the last track.
constexpr u32 kGapSectors = 150;
/// The empty sectors at the start and at the end of a Video CD track.
constexpr u32 kFrontMargin = 30;
constexpr u32 kRearMargin = 45;
/// The last address of a disc, and the size of an 80-minute disc.
constexpr u32 kMostSectors = 100 * 60 * 75 - 2 * fs::kSectorAddressOffset;
constexpr u32 kUsualSectors = 80 * 60 * 75 - fs::kSectorAddressOffset;
/// The time between two points of SEARCH.DAT.
constexpr s64 kSearchStep = kTicksPerSecond / 2;
/// The jump of the scan information.
constexpr s64 kScanJump = 10 * kTicksPerSecond;
/// The number of sectors that the writer collects for one write.
constexpr usize kBatch = 128;

/// The submode of an empty sector in an MPEG file.
constexpr u8 kEmptyInFile = fs::kXaForm2 | fs::kXaRealTime;

/// Gives a number of blocks for a number of bytes.
constexpr u32 blocks_of(u64 bytes) noexcept {
    return static_cast<u32>((bytes + kUserSectorBytes - 1) / kUserSectorBytes);
}

/// Gives the subheader of a pack. file is the XA file number of a Video CD file.
fs::XaSubheader subheader_of(PackKind kind, DiscKind disc, u8 file) noexcept {
    constexpr u8 kVideoMode = fs::kXaForm2 | fs::kXaRealTime | fs::kXaVideo;
    constexpr u8 kAudioMode = fs::kXaForm2 | fs::kXaRealTime | fs::kXaAudio;
    if (disc == DiscKind::super_video_cd) {
        switch (kind) {
            case PackKind::empty: return {1, 0, kEmptyInFile, 0};
            case PackKind::audio: return {1, 1, kAudioMode, 0x80};
            default: return {1, 1, kVideoMode, 0x80};
        }
    }
    switch (kind) {
        case PackKind::video: return {file, 1, kVideoMode, 0x0F};
        case PackKind::still: return {file, 2, kVideoMode, 0x1F};
        case PackKind::still_high: return {file, 3, kVideoMode, 0x3F};
        case PackKind::audio: return {file, 1, kAudioMode, 0x7F};
        default: return {file, 0, kEmptyInFile, 0};
    }
}

/// Writes raw sectors in order to a sink. It collects them, so that the sink gets large writes.
class SectorWriter {
public:
    /// Makes the writer. total is the number of sectors for the progress.
    SectorWriter(fs::BlockSink& sink, u32 total, const Progress& progress, const std::atomic<bool>* cancel)
        : sink_(sink), total_(total), progress_(progress), cancel_(cancel), batch_(kBatch * kRawSectorBytes) {}

    /// Gives the sector that comes next.
    [[nodiscard]] u32 sector() const noexcept { return sector_; }

    /// Writes a Form 1 sector.
    Result<void> form1(const fs::XaSubheader& subheader, std::span<const u8, kUserSectorBytes> user) {
        fs::encode_mode2_form1_sector(sector_, subheader, user, slot());
        return next();
    }
    /// Writes a Form 2 sector.
    Result<void> form2(const fs::XaSubheader& subheader, std::span<const u8, kForm2SectorBytes> user) {
        fs::encode_mode2_form2_sector(sector_, subheader, user, slot());
        return next();
    }
    /// Writes empty Form 1 sectors up to a sector.
    Result<void> data_gap(u32 end) {
        static constexpr std::array<u8, kUserSectorBytes> kZeros{};
        return gap(end, [&] { return form1({}, kZeros); });
    }
    /// Writes empty Form 2 sectors up to a sector.
    Result<void> video_gap(u32 end, const fs::XaSubheader& subheader = {0, 0, fs::kXaForm2, 0}) {
        static constexpr std::array<u8, kForm2SectorBytes> kZeros{};
        return gap(end, [&] { return form2(subheader, kZeros); });
    }
    /// Gives the sectors that it still has to the sink.
    Result<void> flush();

private:
    /// Gives the place of the next sector in the batch.
    std::span<u8, kRawSectorBytes> slot() noexcept {
        return std::span<u8, kRawSectorBytes>(batch_.data() + used_ * kRawSectorBytes, kRawSectorBytes);
    }
    /// Counts a sector, and writes the batch when it is full.
    Result<void> next() {
        ++used_;
        ++sector_;
        return used_ == kBatch ? flush() : Result<void>{};
    }
    /// Writes sectors up to a sector.
    template <class Write>
    Result<void> gap(u32 end, const Write& write) {
        while (sector_ < end) {
            if (auto ok = write(); !ok.ok()) {
                return ok;
            }
        }
        return {};
    }

    fs::BlockSink& sink_;
    u32 total_;
    const Progress& progress_;
    const std::atomic<bool>* cancel_;
    std::vector<u8> batch_;
    usize used_{0};
    u32 sector_{0};
};

/// Gives the batch to the sink and reports the progress.
Result<void> SectorWriter::flush() {
    if (is_cancelled(cancel_)) {
        return fail(ErrorCode::conflict, "The disc was cancelled");
    }
    const auto bytes = std::span<const u8>(batch_).first(used_ * kRawSectorBytes);
    if (auto ok = sink_.write(sector_ - used_, bytes); !ok.ok()) {
        return ok;
    }
    used_ = 0;
    if (progress_) {
        progress_(sector_, total_);
    }
    return {};
}

/// Writes the packs of an MPEG file as Form 2 sectors.
Result<void> write_packs(SectorWriter& out, PackFile& file, DiscKind disc, u8 xa_file, u8 last_submode) {
    std::vector<u8> packs(kBatch * kPackBytes);
    const auto& fields = file.facts().scan_fields;
    usize field = 0;
    for (u32 first = 0; first < file.packs();) {
        const u32 count = std::min<u32>(static_cast<u32>(kBatch), file.packs() - first);
        const auto bytes = std::span<u8>(packs).first(count * kPackBytes);
        if (auto ok = file.read(first, bytes); !ok.ok()) {
            return ok;
        }
        for (u32 i = 0; i < count; ++i) {
            const u32 pack = first + i;
            const std::span<u8, kPackBytes> user(bytes.data() + i * kPackBytes, kPackBytes);
            for (; disc == DiscKind::super_video_cd && field < fields.size() && fields[field].pack == pack; ++field) {
                const ScanField& part = fields[field];
                const auto positions = scan_positions(file.facts().access_points, part.point, part.on_point);
                std::memcpy(user.data() + part.offset, positions.data() + part.first, part.count);
            }
            fs::XaSubheader subheader = subheader_of(file.kind(pack), disc, xa_file);
            if (pack + 1 == file.packs()) {
                subheader.submode = static_cast<u8>(subheader.submode | last_submode);
            }
            if (auto ok = out.form2(subheader, user); !ok.ok()) {
                return ok;
            }
        }
        first += count;
    }
    return {};
}

/// Writes a file of the data track as Form 1 sectors.
Result<void> write_file(SectorWriter& out, const DataFile& file, u8 xa_file) {
    std::array<u8, kUserSectorBytes> user{};
    for (u64 at = 0; at < file.size; at += kUserSectorBytes) {
        const usize size = static_cast<usize>(std::min<u64>(kUserSectorBytes, file.size - at));
        std::fill(user.begin() + static_cast<ssize>(size), user.end(), u8{0});
        if (auto ok = file.read(at, std::span<u8>(user).first(size)); !ok.ok()) {
            return ok;
        }
        const bool last = at + kUserSectorBytes >= file.size;
        const u8 submode = last ? fs::kXaData | fs::kXaEndOfRecord | fs::kXaEndOfFile : fs::kXaData;
        if (auto ok = out.form1({xa_file, 0, submode, 0}, user); !ok.ok()) {
            return ok;
        }
    }
    return {};
}

/// Gives the name of a numbered file.
std::string numbered(const char* format, u32 number) {
    std::array<char, 40> name{};
    std::snprintf(name.data(), name.size(), format, static_cast<unsigned>(number));
    return name.data();
}

}  // namespace

/// Takes the neighbours in the list, and finds the ends of the 10-second range by the time.
std::array<u8, 12> scan_positions(std::span<const AccessPoint> points, usize index, bool on_point) noexcept {
    std::array<u8, 12> out;
    out.fill(0xFF);
    if (index >= points.size()) {
        return out;
    }
    /// Writes a position. The seconds and the frames have bit 7 set.
    const auto put = [&](usize slot, const AccessPoint& point) {
        const fs::BcdAddress address = fs::bcd_address(point.pack);
        out[3 * slot] = address.minute;
        out[3 * slot + 1] = static_cast<u8>(address.second | 0x80U);
        out[3 * slot + 2] = static_cast<u8>(address.frame | 0x80U);
    };
    if (!on_point) {
        put(0, points[index]);
    } else if (index > 0) {
        put(0, points[index - 1]);
    }
    if (index + 1 < points.size()) {
        put(1, points[index + 1]);
    }
    const s64 time = points[index].time;
    const auto back = std::lower_bound(points.begin(), points.end(), time - kScanJump,
                                       [](const AccessPoint& point, s64 value) { return point.time < value; });
    const auto forward = std::upper_bound(points.begin(), points.end(), time + kScanJump,
                                          [](s64 value, const AccessPoint& point) { return value < point.time; });
    // The access point itself is in both ranges, so there is always a result.
    put(2, *back);
    put(3, *(forward - 1));
    return out;
}

/// Rounds the size up to full sectors.
u32 DiscWriter::PlacedFile::sectors() const noexcept {
    return blocks_of(file.size);
}

/// Changes the errors to warnings when any stream is permitted.
bool DiscWriter::accept(const StreamFacts& facts, StreamUse use, const std::string& name, bool any_stream) {
    bool good = true;
    for (Problem& problem : check_stream(facts, disc_.kind, use)) {
        problem.text = name + ": " + problem.text;
        if (problem.level == Problem::Level::error && any_stream) {
            problem.level = Problem::Level::warning;
        }
        good = good && problem.level != Problem::Level::error;
        problems_.push_back(std::move(problem));
    }
    return good;
}

/// Opens the files of the tracks, then those of the segment items. It continues after a bad stream, to find all
/// problems.
Result<void> DiscWriter::open_streams(const PlanOptions& options) {
    // The progress is over the bytes of all files.
    u64 total = 0;
    std::error_code ignored;
    /// Gives the size of a file, or 0. The scan reports a file that is not there.
    const auto size_of = [&](const std::filesystem::path& file) {
        const auto size = std::filesystem::file_size(file, ignored);
        return ignored ? u64{0} : static_cast<u64>(size);
    };
    for (const Track& track : disc_.tracks) {
        total += size_of(track.file);
    }
    for (const Segment& segment : disc_.segments) {
        total += size_of(segment.file);
    }
    u64 before = 0;
    bool good = true;
    /// Opens and checks one file.
    const auto open = [&](const std::filesystem::path& file, StreamUse use, std::vector<PackFile>& to) -> Result<void> {
        OpenOptions scan;
        scan.cancel = options.cancel;
        if (options.progress) {
            scan.progress = [&](u64 done, u64) { options.progress(before + done, total); };
        }
        auto opened = PackFile::open(file, scan);
        const std::string name = path_to_utf8(file.filename());
        if (!opened.ok()) {
            return fail(opened.error().code, name + ": " + opened.error().message);
        }
        good = accept(opened.value().facts(), use, name, options.any_stream) && good;
        to.push_back(std::move(opened).value());
        before += size_of(file);
        return {};
    };
    for (const Track& track : disc_.tracks) {
        if (auto ok = open(track.file, StreamUse::track, track_files_); !ok.ok()) {
            return ok;
        }
    }
    for (const Segment& segment : disc_.segments) {
        if (auto ok = open(segment.file, StreamUse::segment, segment_files_); !ok.ok()) {
            return ok;
        }
    }
    if (!good) {
        const auto first = std::find_if(problems_.begin(), problems_.end(),
                                        [](const Problem& p) { return p.level == Problem::Level::error; });
        return fail(ErrorCode::invalid_argument, first->text);
    }
    return {};
}

/// Puts the bytes into a reader.
void DiscWriter::add_file(std::string path, std::vector<u8> bytes, u32 sector, u8 xa_file) {
    const u64 size = bytes.size();
    files_.push_back({{std::move(path), size, fs::bytes_reader(std::move(bytes))}, sector, xa_file});
}

/// Puts each track after the one before it, and each entry on the nearest access point.
void DiscWriter::place_tracks() {
    const bool vcd = disc_.kind == DiscKind::video_cd;
    u32 at = data_sectors_;
    for (usize i = 0; i < track_files_.size(); ++i) {
        const StreamFacts& facts = track_files_[i].facts();
        TrackPlace place;
        place.number = static_cast<u8>(i + 2);
        place.pregap = at;
        place.sector = at + kGapSectors;
        place.front = vcd ? kFrontMargin : 0;
        place.packs = track_files_[i].packs();
        place.sectors = place.front + place.packs + (vcd ? kRearMargin : 0);
        entries_.push_back({place.number, place.sector});
        for (const s64 time : disc_.tracks[i].entries) {
            // A stream without access points (any_stream) has all its entries at its start.
            const u32 pack =
                facts.access_points.empty() ? 0 : facts.access_points[facts.nearest_access_point(time)].pack;
            place.entries.push_back(place.sector + place.front + pack);
            entries_.push_back({place.number, place.entries.back()});
        }
        at = place.sector + place.sectors;
        tracks_.push_back(std::move(place));
    }
    sectors_ = at + kGapSectors;
}

/// Fills INFO from the disc, the streams and the places, and ENTRIES from the entries.
void DiscWriter::make_tables() {
    const bool vcd = disc_.kind == DiscKind::video_cd;
    InfoTable info;
    info.kind = disc_.kind;
    info.album = disc_.album;
    info.disc_count = disc_.disc_count;
    info.disc_number = disc_.disc_number;
    info.restriction = disc_.restriction;
    info.next_disc_second_track = disc_.next_disc_second_track;
    info.next_disc_second_list = disc_.next_disc_second_list;
    info.extended = !extended_.psd.empty();
    info.psd_bytes = static_cast<u32>(control_.psd.size());
    info.first_segment = segments_.empty() ? kSegmentsSector : segments_.front().sector;
    info.highest_list = static_cast<u16>(disc_.lists.size());
    for (const PackFile& file : track_files_) {
        info.tracks.push_back(file.facts().system());
    }
    for (usize i = 0; i < segments_.size(); ++i) {
        Contents contents = contents_of(segment_files_[i].facts(), disc_.kind);
        for (u32 s = 0; s < segments_[i].segments; ++s) {
            contents.continued = s > 0;
            info.segments.push_back(contents);
        }
    }
    const std::string folder = vcd ? "/VCD/" : "/SVCD/";
    const std::string type = vcd ? ".VCD" : ".SVD";
    add_file(folder + "INFO" + type, make_info(info), kInfoSector);
    add_file(folder + "ENTRIES" + type, make_entries(disc_.kind, entries_), kEntriesSector);
}

/// Places the parts in the order of the disc. The tables that hold addresses come last.
Result<void> DiscWriter::place(const PlanOptions& options) {
    const bool vcd = disc_.kind == DiscKind::video_cd;
    // The segments: each item starts a new segment.
    u32 segment = 0;
    for (const PackFile& file : segment_files_) {
        const u32 count = std::max<u32>(1, (file.packs() + kSegmentSectors - 1) / kSegmentSectors);
        segments_.push_back({segment, count, 0, file.packs()});
        segment += count;
    }
    if (segment > kMaxSegments) {
        return fail(ErrorCode::invalid_argument,
                    "The segment items need " + std::to_string(segment) + " segments. A disc has at most 1980");
    }

    // The playback control has only numbers of items, so it does not need the places of the tracks.
    u32 at = kLotSector;
    if (!disc_.lists.empty()) {
        ItemNumbers numbers;
        u32 entry = 0;
        for (const Track& track : disc_.tracks) {
            numbers.first_entry.push_back(entry);
            entry += static_cast<u32>(track.entries.size()) + 1;
        }
        for (const SegmentPlace& place : segments_) {
            numbers.first_segment.push_back(place.first);
        }
        auto control = make_control(disc_.lists, numbers, vcd ? ControlForm::plain : ControlForm::super_video);
        if (!control.ok()) {
            return control.error();
        }
        control_ = std::move(control).value();
        if (vcd) {
            auto extended = make_control(disc_.lists, numbers, ControlForm::extended);
            if (!extended.ok()) {
                return extended.error();
            }
            extended_ = std::move(extended).value();
        }
        const std::string folder = vcd ? "/VCD/" : "/SVCD/";
        const std::string type = vcd ? ".VCD" : ".SVD";
        add_file(folder + "LOT" + type, control_.lot, kLotSector);
        add_file(folder + "PSD" + type, control_.psd, kPsdSector);
        at = kPsdSector + blocks_of(control_.psd.size());
    }

    // The tables of a Super Video CD. The size of SEARCH.DAT needs only the playing times.
    const u32 tracks_sector = at;
    std::vector<TrackSummary> summaries;
    usize points = 0;
    if (!vcd) {
        for (const PackFile& file : track_files_) {
            summaries.push_back({file.facts().duration, contents_of(file.facts(), disc_.kind)});
            points += static_cast<usize>((file.facts().duration + kSearchStep - 1) / kSearchStep);
        }
        add_file("/SVCD/TRACKS.SVD", make_tracks(summaries), tracks_sector);
        at += 1 + blocks_of(make_search(std::vector<u32>(points)).size());
    }

    // The segments, the extended playback control, then the other files.
    at = std::max(kSegmentsSector, (at + kSegmentsAlign - 1) / kSegmentsAlign * kSegmentsAlign);
    for (SegmentPlace& place : segments_) {
        place.sector = at + place.first * kSegmentSectors;
    }
    at += segment * kSegmentSectors;
    if (!extended_.psd.empty()) {
        const u32 lot_blocks = blocks_of(extended_.lot.size());
        add_file("/EXT/LOT_X.VCD", extended_.lot, at, 1);
        add_file("/EXT/PSD_X.VCD", extended_.psd, at + lot_blocks, 1);
        at += lot_blocks + blocks_of(extended_.psd.size());
    }
    for (const DataFile& file : options.files) {
        if (file.size / kUserSectorBytes >= kMostSectors) {
            return fail(ErrorCode::invalid_argument, "A file is too large for the disc: " + file.path);
        }
        files_.push_back({file, file.size == 0 ? 0 : at, 0});
        at += blocks_of(file.size);
    }
    data_sectors_ = std::max(at, kLeastDataSectors);
    place_tracks();
    if (sectors_ > kMostSectors) {
        return fail(ErrorCode::invalid_argument, "The disc is longer than 100 minutes");
    }
    if (sectors_ > kUsualSectors) {
        problems_.push_back({Problem::Level::warning,
                             "The disc is longer than 80 minutes, so most blank discs are "
                             "too small for it"});
    }
    if (!vcd) {
        std::vector<u32> search;
        for (usize i = 0; i < track_files_.size(); ++i) {
            const StreamFacts& facts = track_files_[i].facts();
            for (s64 time = 0; time < facts.duration; time += kSearchStep) {
                const u32 pack =
                    facts.access_points.empty() ? 0 : facts.access_points[facts.nearest_access_point(time)].pack;
                search.push_back(tracks_[i].sector + pack);
            }
        }
        add_file("/SVCD/SEARCH.DAT", make_search(search), tracks_sector + 1);
    }
    make_tables();
    std::sort(files_.begin(), files_.end(),
              [](const PlacedFile& a, const PlacedFile& b) { return a.sector < b.sector; });
    return {};
}

/// Adds each file with its place and builds the volume in memory.
Result<void> DiscWriter::make_volume(const PlanOptions& options) {
    const bool vcd = disc_.kind == DiscKind::video_cd;
    const fs::DateTime date = options.date.valid() ? options.date : fs::now_local();
    fs::IsoBuilder builder;
    for (const char* folder : {"/CDI", "/EXT", "/SEGMENT"}) {
        if (auto ok = builder.add_folder(folder, date); !ok.ok()) {
            return ok;
        }
    }
    for (const PlacedFile& placed : files_) {
        const DataFile& file = placed.file;
        // An empty file has no place on the disc.
        auto ok = file.size == 0
                      ? builder.add_file(file.path, 0, date, file.read)
                      : builder.add_placed_file(file.path, date, {placed.sector, file.size, false, placed.xa_file});
        if (!ok.ok()) {
            return ok;
        }
    }
    for (const SegmentPlace& place : segments_) {
        const std::string name = numbered(vcd ? "/SEGMENT/ITEM%04u.DAT" : "/SEGMENT/ITEM%04u.MPG", place.first + 1);
        if (auto ok = builder.add_placed_file(
                name, date, {place.sector, static_cast<u64>(place.packs) * kUserSectorBytes, true, 1});
            !ok.ok()) {
            return ok;
        }
    }
    for (const TrackPlace& place : tracks_) {
        const u32 number = place.number - 1U;
        const std::string name = numbered(vcd ? "/MPEGAV/AVSEQ%02u.DAT" : "/MPEG2/AVSEQ%02u.MPG", number);
        const u8 xa_file = vcd ? static_cast<u8>(number) : u8{0};
        if (auto ok = builder.add_placed_file(
                name, date, {place.sector, static_cast<u64>(place.sectors) * kUserSectorBytes, true, xa_file});
            !ok.ok()) {
            return ok;
        }
    }
    fs::IsoBuildOptions iso;
    iso.header.label = disc_.label;
    iso.header.system = "CD-RTOS CD-BRIDGE";
    iso.header.publisher = disc_.publisher;
    iso.header.preparer = disc_.preparer;
    iso.header.application = disc_.application;
    iso.header.volume_set = disc_.album;
    iso.header.created = date;
    iso.header.modified = date;
    iso.level = 1;
    iso.joliet = false;
    iso.xa = true;
    iso.volume_blocks = data_sectors_;
    fs::MemorySink sink(kUserSectorBytes);
    auto built = builder.build(sink, iso);
    if (!built.ok()) {
        return built.error();
    }
    volume_ = sink.take();
    if (volume_.size() > static_cast<usize>(kTableSectors) * kUserSectorBytes) {
        return fail(ErrorCode::invalid_argument, "The data track has too many files and folders");
    }
    volume_ends_ = built.value().record_ends;
    return {};
}

/// Checks the model, then opens the streams, places the parts and makes the volume.
Result<DiscWriter> DiscWriter::plan(Disc disc, const PlanOptions& options) {
    DiscWriter out;
    out.disc_ = std::move(disc);
    out.problems_ = check_disc(out.disc_);
    if (has_errors(out.problems_)) {
        const auto first = std::find_if(out.problems_.begin(), out.problems_.end(),
                                        [](const Problem& p) { return p.level == Problem::Level::error; });
        return fail(ErrorCode::invalid_argument, first->text);
    }
    for (auto step : {&DiscWriter::open_streams, &DiscWriter::place, &DiscWriter::make_volume}) {
        if (auto ok = (out.*step)(options); !ok.ok()) {
            return ok.error();
        }
    }
    return out;
}

/// Writes the volume, the data files with the segments between them, then the tracks.
Result<void> DiscWriter::write(fs::BlockSink& raw, const Progress& progress, const std::atomic<bool>* cancel) {
    if (raw.block_size() != kRawSectorBytes) {
        return fail(ErrorCode::invalid_argument, "A Video CD needs a sink with 2352-byte blocks");
    }
    SectorWriter out(raw, sectors_, progress, cancel);
    // The volume descriptors and the folders.
    for (usize at = 0; at + kUserSectorBytes <= volume_.size(); at += kUserSectorBytes) {
        const bool last = std::binary_search(volume_ends_.begin(), volume_ends_.end(), out.sector());
        const u8 submode = last ? fs::kXaData | fs::kXaEndOfRecord | fs::kXaEndOfFile : fs::kXaData;
        const std::span<const u8, kUserSectorBytes> user(volume_.data() + at, kUserSectorBytes);
        if (auto ok = out.form1({0, 0, submode, 0}, user); !ok.ok()) {
            return ok;
        }
    }
    // The files of the data track, with the segments between them.
    usize next_segment = 0;
    /// Writes the segments that come before a sector.
    const auto write_segments = [&](u32 end) -> Result<void> {
        for (; next_segment < segments_.size() && segments_[next_segment].sector < end; ++next_segment) {
            const SegmentPlace& place = segments_[next_segment];
            if (auto ok = out.data_gap(place.sector); !ok.ok()) {
                return ok;
            }
            PackFile& file = segment_files_[next_segment];
            if (auto ok = write_packs(out, file, disc_.kind, 1, fs::kXaEndOfRecord | fs::kXaEndOfFile); !ok.ok()) {
                return ok;
            }
            const u32 segment_end = place.sector + place.segments * kSegmentSectors;
            if (auto ok = out.video_gap(segment_end, {1, 0, kEmptyInFile, 0}); !ok.ok()) {
                return ok;
            }
        }
        return {};
    };
    for (const PlacedFile& placed : files_) {
        if (placed.file.size == 0) {
            continue;
        }
        if (auto ok = write_segments(placed.sector); !ok.ok()) {
            return ok;
        }
        if (auto ok = out.data_gap(placed.sector); !ok.ok()) {
            return ok;
        }
        if (auto ok = write_file(out, placed.file, placed.xa_file); !ok.ok()) {
            return ok;
        }
    }
    if (auto ok = write_segments(data_sectors_); !ok.ok()) {
        return ok;
    }
    if (auto ok = out.data_gap(data_sectors_); !ok.ok()) {
        return ok;
    }
    // The MPEG tracks. Only the files of a Video CD have margins.
    for (usize i = 0; i < tracks_.size(); ++i) {
        const TrackPlace& place = tracks_[i];
        const bool margins = place.front > 0;
        const u8 xa_file = static_cast<u8>(place.number - 1);
        if (auto ok = out.video_gap(place.sector); !ok.ok()) {
            return ok;
        }
        const fs::XaSubheader margin{xa_file, 0, kEmptyInFile, 0};
        if (auto ok = out.video_gap(place.sector + place.front, margin); !ok.ok()) {
            return ok;
        }
        const u8 last = margins ? u8{fs::kXaEndOfRecord} : u8{fs::kXaEndOfRecord | fs::kXaEndOfFile};
        if (auto ok = write_packs(out, track_files_[i], disc_.kind, xa_file, last); !ok.ok()) {
            return ok;
        }
        if (margins) {
            const u32 end = place.sector + place.sectors;
            if (auto ok = out.video_gap(end - 1, margin); !ok.ok()) {
                return ok;
            }
            if (auto ok = out.video_gap(end, {xa_file, 0, kEmptyInFile | fs::kXaEndOfFile, 0}); !ok.ok()) {
                return ok;
            }
        }
    }
    if (auto ok = out.video_gap(sectors_); !ok.ok()) {
        return ok;
    }
    return out.flush();
}

/// Writes one entry for each track, with the times from the start of the BIN file.
std::string DiscWriter::cue_sheet(std::string_view bin_name) const {
    /// Gives an INDEX line. The sectors of a CUE sheet count from the start of the BIN file.
    const auto index = [](u32 number, u32 sector) {
        std::array<char, 40> line{};
        std::snprintf(line.data(), line.size(), "    INDEX %02u %02u:%02u:%02u\r\n", static_cast<unsigned>(number),
                      static_cast<unsigned>(sector / 4500), static_cast<unsigned>(sector / 75 % 60),
                      static_cast<unsigned>(sector % 75));
        return std::string(line.data());
    };
    const std::string flags = "    FLAGS DCP\r\n";
    std::string out =
        "FILE \"" + std::string(bin_name) + "\" BINARY\r\n  TRACK 01 MODE2/2352\r\n" + flags + index(1, 0);
    for (const TrackPlace& place : tracks_) {
        out += numbered("  TRACK %02u MODE2/2352\r\n", place.number) + flags;
        out += index(0, place.pregap) + index(1, place.sector);
        // The other entries are index points. An index point must be after the one before it.
        u32 number = 2;
        u32 last = place.sector;
        for (const u32 sector : place.entries) {
            if (sector > last && number <= 99) {
                out += index(number++, sector);
                last = sector;
            }
        }
    }
    return out;
}

}  // namespace dc::vcd

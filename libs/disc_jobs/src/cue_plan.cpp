// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/disc_jobs/cue_plan.hpp>

#include "cue_audio.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <system_error>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// The sample frames of one decode step, so that a cancel stops quickly.
constexpr usize kStepFrames = 16384;

/// The extensions that the plan tries when the file of a FILE line is not there.
constexpr std::array<const char*, 8> kAudioExtensions = {".flac", ".wav", ".wv",  ".ape",
                                                         ".aiff", ".aif", ".m4a", ".tak"};

/// Gives the kind of a FILE type. BINARY and MOTOROLA are raw samples; other types are decoded.
BurnFileKind file_kind(const std::string& type) {
    std::string upper = text::ascii_upper(type);
    if (upper == "BINARY") {
        return BurnFileKind::raw_little_endian;
    }
    if (upper == "MOTOROLA") {
        return BurnFileKind::raw_big_endian;
    }
    return BurnFileKind::decoded;
}

/// Finds the file of a FILE line: the name relative to the folder, or the same name with another
/// audio extension. A FILE name with Windows separators also works. It fails with not_found.
Result<std::filesystem::path> find_file(const std::string& name, const std::filesystem::path& folder,
                                        std::vector<std::string>& notes) {
    std::string portable = name;
    std::replace(portable.begin(), portable.end(), '\\', '/');
    std::filesystem::path path(portable);
    if (path.is_relative()) {
        path = folder / path;
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) {
        return path;
    }
    for (const auto* extension : kAudioExtensions) {
        auto other = path;
        other.replace_extension(extension);
        if (std::filesystem::is_regular_file(other, ec)) {
            notes.push_back("The sheet names " + name + "; the burn uses " + other.filename().string() + ".");
            return other;
        }
    }
    return fail(ErrorCode::not_found, "The file " + name + " of the CUE sheet is not there");
}

/// Gives the length of a file in sample frames. A decoded file is decoded once; a raw file has
/// 4 bytes for each frame, and a CDG file 2448 bytes for each 588 frames.
Result<s64> measure(const std::filesystem::path& file, BurnFileKind kind, std::vector<std::string>& notes,
                    const JobControl& control) {
    if (kind == BurnFileKind::raw_cdg) {
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + file.string());
        }
        const auto sector = static_cast<std::uintmax_t>(kCdgSectorBytes);
        if (bytes % sector != 0) {
            notes.push_back(file.filename().string() +
                            " does not end on a whole 2448-byte sector; the burn leaves out the last " +
                            std::to_string(bytes % sector) + " bytes.");
        }
        return static_cast<s64>(bytes / sector) * kSectorFrames;
    }
    if (kind != BurnFileKind::decoded) {
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(file, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot read " + file.string());
        }
        if (bytes % static_cast<std::uintmax_t>(kFrameBytes) != 0) {
            notes.push_back(file.filename().string() +
                            " does not end on a whole sample; the burn leaves out the last " +
                            std::to_string(bytes % static_cast<std::uintmax_t>(kFrameBytes)) + " bytes.");
        }
        return static_cast<s64>(bytes / static_cast<std::uintmax_t>(kFrameBytes));
    }
    auto decoder = open_decoder(file);
    if (!decoder.ok()) {
        return decoder.error();
    }
    const auto& info = decoder.value()->info();
    if (info.sample_rate != kCdRate || info.channels != 2) {
        notes.push_back(file.filename().string() + " is " + std::to_string(info.sample_rate) + " Hz with " +
                        std::to_string(info.channels) + " channels; the burn converts it to 44100 Hz stereo.");
    }
    std::vector<f32> buffer(kStepFrames * 2);
    s64 frames = 0;
    for (;;) {
        if (control.cancelled()) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        auto read = decoder.value()->read(buffer);
        if (!read.ok()) {
            return read.error();
        }
        if (read.value() == 0) {
            break;
        }
        frames += static_cast<s64>(read.value());
    }
    return frames;
}

/// Tells if an ISRC has 12 characters A-Z and 0-9.
bool valid_isrc(const std::string& isrc) {
    return isrc.size() == 12 && std::all_of(isrc.begin(), isrc.end(), [](unsigned char c) {
               return std::isdigit(c) != 0 || (c >= 'A' && c <= 'Z');
           });
}

/// Tells if a catalogue number has 13 digits.
bool valid_mcn(const std::string& mcn) {
    return mcn.size() == 13 &&
           std::all_of(mcn.begin(), mcn.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

/// Tells if a track has a flag.
bool has_flag(const formats::CueTrack& track, const char* flag) {
    return std::any_of(track.flags.begin(), track.flags.end(),
                       [flag](const std::string& f) { return text::same_name_ascii(f, flag); });
}

/// One audio file of the sheet.
struct PlanFile {
    std::filesystem::path path;  ///< The file that the burn reads.
    BurnFileKind kind{BurnFileKind::decoded};
    s64 frames{0};              ///< The sample frames of the file.
    s64 sectors{0};             ///< The sectors of the file, with the last part sector.
    s64 start{0};               ///< The first sector of the file in the joined files.
    std::filesystem::path cdg;  ///< The .cdg file next to the audio file, or empty.
};

/// One track of the sheet, with its positions in sectors of the joined files.
struct PlanTrack {
    const formats::CueTrack* cue{nullptr};  ///< The track in the sheet.
    s64 index0{-1};                         ///< INDEX 00, or -1.
    s64 index1{0};                          ///< INDEX 01.
    std::vector<s64> later;                 ///< INDEX 02 and up.
};

/// Adds the audio of joined-file sectors [from, to) to the segments: the parts of the files, and
/// silence for the part sector at the end of a file.
void add_audio(std::vector<BurnSegment>& segments, const std::vector<PlanFile>& files, s64 from, s64 to) {
    for (const auto& file : files) {
        const s64 begin = std::max(from, file.start);
        const s64 end = std::min(to, file.start + file.sectors);
        if (begin >= end) {
            continue;
        }
        const s64 first = (begin - file.start) * kSectorFrames;
        const s64 last = std::min((end - file.start) * kSectorFrames, file.frames);
        if (last > first) {
            if (!segments.empty() && segments.back().file == file.path &&
                segments.back().first + segments.back().frames == first) {
                segments.back().frames += last - first;
            } else {
                segments.push_back(BurnSegment{file.path, file.kind, first, last - first, file.cdg});
            }
        }
        const s64 silence = (end - begin) * kSectorFrames - std::max<s64>(last - first, 0);
        if (silence > 0) {
            segments.push_back(BurnSegment{{}, BurnFileKind::decoded, 0, silence, {}});
        }
    }
}

/// Adds silence of a number of sectors to the segments.
void add_silence(std::vector<BurnSegment>& segments, s64 sectors) {
    if (sectors <= 0) {
        return;
    }
    if (!segments.empty() && segments.back().file.empty()) {
        segments.back().frames += sectors * kSectorFrames;
    } else {
        segments.push_back(BurnSegment{{}, BurnFileKind::decoded, 0, sectors * kSectorFrames, {}});
    }
}

/// Gives the text of a track number for messages.
std::string track_name(const formats::CueTrack& track) {
    return "Track " + std::to_string(track.number);
}

/// Gives the upper-case text of a TRACK type.
std::string upper_type(const std::string& type) {
    std::string upper = text::ascii_upper(type);
    return upper;
}

/// Makes the CD-TEXT of a sheet, or nothing when the sheet has no text.
std::optional<cd::CdText> make_cd_text(const formats::CueSheet& sheet, const std::vector<PlanTrack>& tracks) {
    cd::CdTextBlock block;
    block.block = 0;
    block.language = 0x09;  // English.
    block.charset = 0x00;   // ISO 8859-1.
    block.album.title = sheet.title;
    block.album.performer = sheet.performer;
    block.album.songwriter = sheet.songwriter;
    bool any = !sheet.title.empty() || !sheet.performer.empty() || !sheet.songwriter.empty();
    for (const auto& track : tracks) {
        cd::CdTextEntry entry;
        entry.title = track.cue->title;
        entry.performer = track.cue->performer;
        entry.songwriter = track.cue->songwriter;
        any = any || !entry.title.empty() || !entry.performer.empty() || !entry.songwriter.empty();
        block.tracks.push_back(std::move(entry));
    }
    if (!any) {
        return std::nullopt;
    }
    cd::CdText text;
    text.blocks.push_back(std::move(block));
    return text;
}

/// Reads the CD-TEXT of a CDTEXTFILE: CD-TEXT packs of 18 bytes, after a header of 4 bytes or before one more byte
/// when the file has them. It fails when the file cannot be read or has no good packs.
Result<cd::CdText> read_cd_text_file(const std::filesystem::path& path) {
    const auto read = read_whole_file(path);
    if (!read) {
        return fail(ErrorCode::not_found, "Cannot open the file " + path.string());
    }
    const std::vector<u8>& bytes = read.value();
    constexpr usize kPack = cd::cd_text_pack_size;
    usize first = 0;
    if (bytes.size() % kPack == 4) {
        first = 4;
    }
    const usize count = (bytes.size() - first) / kPack;
    if (count == 0 || count > 256 * 8) {
        return fail(ErrorCode::parse, "The file " + path.string() + " has no CD-TEXT packs");
    }
    std::vector<u8> response(4 + count * kPack, 0);
    const usize length = response.size() - 2;
    response[0] = static_cast<u8>(length >> 8U);
    response[1] = static_cast<u8>(length & 0xFFU);
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(first), count * kPack, response.begin() + 4);
    auto text = cd::parse_cd_text(response);
    if (!text.ok()) {
        return text.error();
    }
    if (text.value().blocks.empty()) {
        return fail(ErrorCode::parse, "The file " + path.string() + " has no good CD-TEXT");
    }
    return text;
}

}  // namespace

/// Makes the plan of a parsed CUE sheet.
Result<CueBurnPlan> plan_cue_burn(const formats::CueSheet& sheet, const std::filesystem::path& folder,
                                  const CueBurnPlanOptions& options, const JobControl& control) {
    CueBurnPlan plan;
    auto& notes = plan.notes;

    // The files, joined in order, each to a whole sector.
    std::vector<PlanFile> files;
    s64 joined = 0;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        const auto& cue_file = sheet.files[f];
        PlanFile file;
        file.kind = file_kind(cue_file.type);
        const auto cdg_tracks = std::count_if(cue_file.tracks.begin(), cue_file.tracks.end(),
                                              [](const formats::CueTrack& t) { return upper_type(t.type) == "CDG"; });
        if (cdg_tracks > 0) {
            if (file.kind != BurnFileKind::raw_little_endian) {
                return fail(ErrorCode::unsupported, "A CDG track must be in a BINARY file with 2448-byte sectors (" +
                                                        cue_file.path + " is " + cue_file.type + ")");
            }
            if (static_cast<usize>(cdg_tracks) != cue_file.tracks.size()) {
                return fail(ErrorCode::invalid_argument,
                            cue_file.path + " has CDG tracks and AUDIO tracks; all its tracks must be CDG tracks");
            }
            file.kind = BurnFileKind::raw_cdg;
            plan.layout.rw_subcode = true;
        }
        auto found = find_file(cue_file.path, folder, notes);
        if (!found.ok()) {
            return found.error();
        }
        file.path = std::move(found.value());
        auto frames = measure(file.path, file.kind, notes, control);
        if (!frames.ok()) {
            return frames.error();
        }
        file.frames = frames.value();
        file.sectors = (file.frames + kSectorFrames - 1) / kSectorFrames;
        if (file.frames % kSectorFrames != 0) {
            notes.push_back(file.path.filename().string() + " does not end on a whole sector; the burn adds " +
                            std::to_string(file.sectors * kSectorFrames - file.frames) + " samples of silence.");
        }
        if (options.cdg_files && file.kind != BurnFileKind::raw_cdg) {
            auto cdg = file.path;
            cdg.replace_extension(".cdg");
            std::error_code ec;
            if (std::filesystem::is_regular_file(cdg, ec)) {
                const auto bytes = std::filesystem::file_size(cdg, ec);
                const auto need = static_cast<std::uintmax_t>(file.sectors) * kSubcodeBytes;
                if (!ec && bytes > 0) {
                    file.cdg = cdg;
                    plan.layout.rw_subcode = true;
                    notes.push_back("The burn writes the CD+G graphics of " + cdg.filename().string() + ".");
                    if (bytes < need) {
                        notes.push_back(cdg.filename().string() + " is shorter than " + file.path.filename().string() +
                                        "; the sectors after its end get no graphics.");
                    }
                }
            }
        }
        file.start = joined;
        joined += file.sectors;
        files.push_back(std::move(file));
        control.report(f + 1, sheet.files.size());
    }

    // The tracks with their indexes in sectors of the joined files.
    std::vector<PlanTrack> tracks;
    for (usize f = 0; f < sheet.files.size(); ++f) {
        for (const auto& cue_track : sheet.files[f].tracks) {
            const std::string type = upper_type(cue_track.type);
            if (type != "AUDIO" && type != "CDG") {
                return fail(ErrorCode::unsupported, track_name(cue_track) + " is a data track (" + cue_track.type +
                                                        "); a CUE sheet burn writes only audio tracks");
            }
            PlanTrack track;
            track.cue = &cue_track;
            bool has_index1 = false;
            for (const auto& index : cue_track.indexes) {
                const usize in = index.file.value_or(f);
                if (in >= files.size()) {
                    return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has an index in no file");
                }
                if (static_cast<s64>(index.frames) > files[in].sectors) {
                    return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has INDEX " +
                                                                 std::to_string(index.number) + " after the end of " +
                                                                 files[in].path.filename().string());
                }
                const s64 at = files[in].start + static_cast<s64>(index.frames);
                if (index.number == 0) {
                    track.index0 = at;
                } else if (index.number == 1) {
                    track.index1 = at;
                    has_index1 = true;
                } else {
                    track.later.push_back(at);
                }
            }
            if (!has_index1) {
                return fail(ErrorCode::invalid_argument, track_name(cue_track) + " has no INDEX 01");
            }
            tracks.push_back(std::move(track));
        }
    }
    if (tracks.empty()) {
        return fail(ErrorCode::invalid_argument, "The CUE sheet has no track");
    }
    if (tracks.size() > 99) {
        return fail(ErrorCode::invalid_argument, "The CUE sheet has more than 99 tracks");
    }
    const auto& first = tracks.front();
    if (first.index1 != 0 || (first.index0 >= 0 && first.index0 < first.index1)) {
        return fail(ErrorCode::unsupported,
                    "The CUE sheet has audio before INDEX 01 of track 1 (a hidden track), which is not supported");
    }
    if (first.cue->pregap && *first.cue->pregap > 150) {
        return fail(ErrorCode::unsupported, "Track 1 has a PREGAP longer than 2 seconds, which is not supported");
    }

    for (usize t = 0; t < tracks.size(); ++t) {
        auto& track = tracks[t];
        const auto& cue = *track.cue;
        if (cue.number != static_cast<int>(t + 1)) {
            notes.push_back(track_name(cue) + " is track " + std::to_string(t + 1) + " on the disc.");
        }
        const s64 start = track.index0 >= 0 ? track.index0 : track.index1;
        const s64 end =
            t + 1 < tracks.size() ? (tracks[t + 1].index0 >= 0 ? tracks[t + 1].index0 : tracks[t + 1].index1) : joined;
        if (track.index0 > track.index1 || end <= track.index1 || (t > 0 && start < tracks[t - 1].index1)) {
            return fail(ErrorCode::invalid_argument, track_name(cue) + " has indexes that are not in order");
        }
        std::sort(track.later.begin(), track.later.end());

        cd::BurnTrack burn;
        const s64 pregap_silence = t > 0 ? static_cast<s64>(cue.pregap.value_or(0)) : 0;
        const s64 postgap = static_cast<s64>(cue.postgap.value_or(0));
        burn.pregap = static_cast<s32>(track.index1 - start + pregap_silence);
        burn.sectors = static_cast<s32>(end - track.index1 + postgap);
        for (const s64 index : track.later) {
            if (index <= track.index1 || index >= end) {
                return fail(ErrorCode::invalid_argument, track_name(cue) + " has an index outside the track");
            }
            burn.indexes.push_back(static_cast<s32>(index - track.index1));
        }
        if (!cue.isrc.empty()) {
            if (valid_isrc(cue.isrc)) {
                burn.isrc = cue.isrc;
            } else {
                notes.push_back(track_name(cue) + " has a bad ISRC (" + cue.isrc + "); the burn does not write it.");
            }
        }
        burn.pre_emphasis = has_flag(cue, "PRE");
        burn.copy_permitted = has_flag(cue, "DCP");
        if (has_flag(cue, "4CH")) {
            notes.push_back(track_name(cue) + " has the 4CH flag; the burn writes it as a stereo track.");
        }
        plan.layout.tracks.push_back(std::move(burn));

        add_silence(plan.segments, pregap_silence);
        add_audio(plan.segments, files, start, end);
        add_silence(plan.segments, postgap);
    }

    if (!sheet.catalog.empty()) {
        if (valid_mcn(sheet.catalog)) {
            plan.layout.mcn = sheet.catalog;
        } else {
            notes.push_back("The CATALOG number " + sheet.catalog +
                            " does not have 13 digits; the burn does not write it.");
        }
    }
    if (options.cd_text) {
        // The packs of a CDTEXTFILE as they are, else the text of the sheet.
        if (!sheet.cdtextfile.empty()) {
            std::string name = sheet.cdtextfile;
            std::replace(name.begin(), name.end(), '\\', '/');
            std::filesystem::path path(name);
            auto text = read_cd_text_file(path.is_relative() ? folder / path : path);
            if (text.ok()) {
                plan.layout.cd_text = std::move(text.value());
            } else {
                notes.push_back("The CDTEXTFILE cannot be used (" + text.error().message +
                                "); the CD-TEXT comes from the sheet.");
            }
        }
        if (!plan.layout.cd_text) {
            plan.layout.cd_text = make_cd_text(sheet, tracks);
        }
    }
    if (auto valid = cd::validate_layout(plan.layout); !valid.ok()) {
        return valid.error();
    }
    return plan;
}

/// Reads a CUE sheet file and makes its plan.
Result<CueBurnPlan> read_cue_burn(const std::filesystem::path& cue, const CueBurnPlanOptions& options,
                                  const JobControl& control) {
    auto sheet = formats::read_cue(cue);
    if (!sheet.ok()) {
        return sheet.error();
    }
    return plan_cue_burn(sheet.value(), cue.parent_path(), options, control);
}

}  // namespace dc::disc_jobs

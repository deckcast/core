// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/disc_jobs/drive_offset.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

namespace dc::disc_jobs {

namespace {

/// Reads a whole file. Gives nothing when it cannot be read.
std::optional<std::vector<u8>> read_file(const std::filesystem::path& file) {
    auto bytes = read_whole_file(file);
    if (!bytes) {
        return std::nullopt;
    }
    return std::move(bytes).value();
}

/// Writes a file through a temporary file. A failure is ignored: the cache is only a cache.
void write_cache(const std::filesystem::path& file, const std::string& data) {
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    auto tmp = file;
    tmp += ".part";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
    }
}

/// Downloads the list and gives the bytes of the answer.
Result<std::string> download(net::HttpClient& http) {
    net::HttpRequest request;
    request.url = cd::drive_offsets_url();
    auto response = http.send(request);
    if (!response.ok()) {
        return response.error();
    }
    if (response.value().status != 200) {
        return fail(ErrorCode::io, "The AccurateRip server gave HTTP status " +
                                       std::to_string(response.value().status) + " for the drive offset list");
    }
    return std::move(response.value().body);
}

/// Reads the list from bytes.
Result<std::vector<cd::DriveOffset>> parse(const std::string& data) {
    const auto* bytes = reinterpret_cast<const u8*>(data.data());
    return cd::parse_drive_offsets(std::span<const u8>(bytes, data.size()));
}

}  // namespace

/// Downloads the list, then reads it.
Result<std::vector<cd::DriveOffset>> fetch_drive_offsets(net::HttpClient& http) {
    auto data = download(http);
    if (!data.ok()) {
        return data.error();
    }
    return parse(data.value());
}

/// Uses a new cache file, else downloads the list, else uses an old cache file.
Result<std::vector<cd::DriveOffset>> load_drive_offsets(net::HttpClient* http, const std::filesystem::path& cache,
                                                        std::chrono::hours max_age) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(cache, ec);
    const bool present = !ec;
    const bool fresh = present && std::filesystem::file_time_type::clock::now() - time < max_age;
    std::optional<Result<std::vector<cd::DriveOffset>>> from_file;
    if (present) {
        if (auto bytes = read_file(cache)) {
            from_file = cd::parse_drive_offsets(*bytes);
        }
    }
    if (from_file && from_file->ok() && (fresh || http == nullptr)) {
        return std::move(*from_file);
    }
    if (http != nullptr) {
        auto data = download(*http);
        if (data.ok()) {
            auto list = parse(data.value());
            if (list.ok()) {
                write_cache(cache, data.value());
                return list;
            }
            if (!from_file || !from_file->ok()) {
                return list.error();
            }
        } else if (!from_file || !from_file->ok()) {
            return data.error();
        }
    }
    if (from_file) {
        return std::move(*from_file);
    }
    return fail(ErrorCode::not_found, "There is no drive offset list in " + cache.string());
}

/// Makes the AccurateRip name of the drive and finds it.
std::optional<s32> drive_offset_of(const std::vector<cd::DriveOffset>& list, const cd::DriveIdentity& drive) {
    if (drive.vendor.empty() && drive.product.empty()) {
        return std::nullopt;
    }
    return cd::find_drive_offset(list, cd::accuraterip_drive_name(drive));
}

/// Reads frame 450 of each track with the reader and compares it with the database entries.
Result<std::vector<cd::OffsetVote>> detect_offset_with_disc(cd::DiscReader& reader, const cd::Toc& toc,
                                                            const AccurateRipData& accuraterip, s32 range) {
    if (!accuraterip.found) {
        return std::vector<cd::OffsetVote>{};
    }
    return cd::detect_read_offset(reader, toc, accuraterip.entries, range);
}

/// Reads the lines of the file, replaces the lines of this disc, writes the file, then adds the votes
/// of each disc of the drive to a finder.
Result<KeyDiscResult> add_key_disc(const std::filesystem::path& file, const std::string& drive,
                                   const std::string& disc_id, const std::vector<cd::OffsetVote>& votes) {
    struct Line {
        std::string drive;
        std::string disc;
        cd::OffsetVote vote;
    };
    std::vector<Line> lines;
    {
        std::ifstream in(file, std::ios::binary);
        std::string text;
        while (std::getline(in, text)) {
            std::vector<std::string> parts;
            usize start = 0;
            for (usize tab = text.find('\t'); tab != std::string::npos; tab = text.find('\t', start)) {
                parts.push_back(text.substr(start, tab - start));
                start = tab + 1;
            }
            parts.push_back(text.substr(start));
            if (parts.size() != 5) {
                continue;
            }
            try {
                lines.push_back({parts[0], parts[1], {std::stoi(parts[2]), std::stoi(parts[3]), std::stoi(parts[4])}});
            } catch (const std::exception&) {
                continue;  // A bad line is left out.
            }
        }
    }
    std::erase_if(lines, [&](const Line& l) { return l.drive == drive && l.disc == disc_id; });
    for (const auto& v : votes) {
        lines.push_back({drive, disc_id, v});
    }
    std::string text;
    for (const auto& l : lines) {
        text += l.drive + "\t" + l.disc + "\t" + std::to_string(l.vote.offset) + "\t" + std::to_string(l.vote.tracks) +
                "\t" + std::to_string(l.vote.confidence) + "\n";
    }
    write_cache(file, text);
    if (!std::filesystem::exists(file) && !text.empty()) {
        return fail(ErrorCode::io, "Cannot write the file " + file.string());
    }
    std::vector<std::string> discs;
    for (const auto& l : lines) {
        if (l.drive == drive && std::find(discs.begin(), discs.end(), l.disc) == discs.end()) {
            discs.push_back(l.disc);
        }
    }
    cd::OffsetFinder finder;
    for (const auto& d : discs) {
        std::vector<cd::OffsetVote> disc_votes;
        for (const auto& l : lines) {
            if (l.drive == drive && l.disc == d) {
                disc_votes.push_back(l.vote);
            }
        }
        finder.add_disc(disc_votes);
    }
    KeyDiscResult out;
    out.decision = finder.decision();
    out.votes = finder.votes();
    out.discs = static_cast<int>(discs.size());
    return out;
}

/// Reads the list, then checks the disc with AccurateRip and adds its votes to the file.
OffsetSearch find_read_offset(net::HttpClient& http, cd::DiscReader& reader, const DiscInfo& disc,
                              const std::filesystem::path& cache, const std::filesystem::path& votes_file) {
    using KeyDisc = OffsetSearch::KeyDisc;
    OffsetSearch out;
    out.drive = cd::accuraterip_drive_name(disc.drive);
    if (auto list = load_drive_offsets(&http, cache); list.ok()) {
        out.listed = drive_offset_of(list.value(), disc.drive);
    } else {
        out.list_error = list.error().message;
    }
    if (disc.audio_track_count() == 0) {
        out.key_disc = KeyDisc::no_audio;
        return out;
    }
    auto accuraterip = fetch_accuraterip(http, disc.accuraterip);
    if (!accuraterip.ok()) {
        out.error = "AccurateRip: " + accuraterip.error().message;
        return out;
    }
    if (!accuraterip.value().found) {
        out.key_disc = KeyDisc::unknown;
        return out;
    }
    auto votes = detect_offset_with_disc(reader, disc.toc, accuraterip.value());
    if (!votes.ok()) {
        out.error = votes.error().message;
        return out;
    }
    out.votes = std::move(votes).value();
    auto discs = add_key_disc(votes_file, out.drive, disc.accuraterip.file_name(), out.votes);
    if (!discs.ok()) {
        out.error = discs.error().message;
        return out;
    }
    out.discs = std::move(discs).value();
    out.key_disc = KeyDisc::checked;
    return out;
}

/// Writes the list, the votes of the disc and the decision.
std::vector<std::string> offset_search_lines(const OffsetSearch& search) {
    using KeyDisc = OffsetSearch::KeyDisc;
    std::vector<std::string> lines{"Drive: " + search.drive};
    if (search.listed) {
        lines.push_back("Drive offset list: " + signed_offset(*search.listed) + " samples");
    } else if (search.list_error.empty()) {
        lines.emplace_back("Drive offset list: the drive is not in the list");
    } else {
        lines.push_back("Drive offset list: " + search.list_error);
    }
    for (const auto& v : search.votes) {
        lines.push_back("Key disc: " + signed_offset(v.offset) + " samples (" + std::to_string(v.tracks) +
                        " tracks, confidence " + std::to_string(v.confidence) + ")");
    }
    switch (search.key_disc) {
        case KeyDisc::no_audio:
            lines.emplace_back("Key disc: the disc has no audio track, so it cannot check the offset");
            return lines;
        case KeyDisc::unknown:
            lines.emplace_back("Key disc: AccurateRip does not have this disc. Use a disc that it has");
            return lines;
        case KeyDisc::failed: lines.push_back("Key disc: " + search.error); return lines;
        case KeyDisc::checked: break;
    }
    if (search.votes.empty()) {
        lines.push_back("Key disc: no offset from " + signed_offset(-cd::offset_search_range) + " to " +
                        signed_offset(cd::offset_search_range) + " samples matches this disc");
    }
    const auto& d = search.discs.decision;
    lines.push_back(d.found ? "Read offset: " + signed_offset(d.offset) + " samples (" + std::to_string(d.tracks) +
                                  " tracks on " + std::to_string(d.discs) + " discs)"
                            : "Read offset: not certain after " + std::to_string(search.discs.discs) +
                                  " discs. Use another key disc");
    return lines;
}

/// Adds the plus sign.
std::string signed_offset(s32 samples) {
    return (samples > 0 ? "+" : "") + std::to_string(samples);
}

}  // namespace dc::disc_jobs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "rip_repair.hpp"

#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/offset.hpp>

#include <algorithm>
#include <string>

namespace dc::disc_jobs {

/// Calculates the CRCs and the HDCD report of each file, and the CRCs and the AccurateRip checksums of the TOC range of
/// each track, from the audio after a repair. Then it checks the AccurateRip result again.
Result<void> recalculate(DiscAudio& audio, std::vector<FileState>& files, const DiscInfo& disc,
                         const std::optional<AccurateRipData>& accuraterip) {
    const auto& toc = disc.toc;
    const auto tracks = toc.audio_tracks();
    std::vector<u8> buffer(256 * cd::sector_bytes);
    // Gives the bytes of a range to a function, part by part.
    const auto each_part = [&](s64 first, s64 end, const auto& use) -> Result<void> {
        for (s64 p = first; p < end;) {
            const auto n = static_cast<usize>(std::min<s64>(end - p, std::ssize(buffer)));
            const auto part = std::span<u8>(buffer).first(n);
            if (auto ok = audio.read(p, part); !ok.ok()) {
                return ok;
            }
            use(std::span<const u8>(part));
            p += static_cast<s64>(n);
        }
        return {};
    };
    for (auto& f : files) {
        cd::Crc32 crc;
        cd::Crc32SkipZero crc_skip_zero;
        f.hdcd.reset();
        auto ok = each_part(f.first_byte(), f.end_byte(), [&](std::span<const u8> part) {
            crc.update(part);
            crc_skip_zero.update(part);
            f.hdcd.add(part);
        });
        if (!ok.ok()) {
            return ok;
        }
        f.result.file_crc32 = crc.value();
        f.result.file_crc32_skip_zero = crc_skip_zero.value();
        f.keep_hdcd();

        auto& rip = f.result.rip;
        const usize index = f.result.plan.toc_index;
        const s64 first = s64{rip.first_lba} * kSectorBytes;
        const s64 bytes = s64{rip.sectors} * kSectorBytes;
        cd::AccurateRipChecksum checksum(static_cast<u64>(bytes / 4), index == tracks.front(), index == tracks.back());
        cd::Crc32 rip_crc;
        cd::Crc32SkipZero rip_crc_skip_zero;
        ok = each_part(first, first + bytes, [&](std::span<const u8> part) {
            checksum.update(part);
            rip_crc.update(part);
            rip_crc_skip_zero.update(part);
        });
        if (!ok.ok()) {
            return ok;
        }
        rip.accuraterip_v1 = checksum.v1();
        rip.accuraterip_v2 = checksum.v2();
        rip.crc32 = rip_crc.value();
        rip.crc32_skip_zero = rip_crc_skip_zero.value();
        if (accuraterip && accuraterip->found) {
            f.result.accurate = cd::match_accuraterip(accuraterip->entries, disc.accuraterip, f.audio_index,
                                                      rip.accuraterip_v1, rip.accuraterip_v2);
        }
    }
    return {};
}

/// Calculates the CTDB checksums of the audio of all tracks again, after a repair.
Result<cd::CtdbAccumulator> accumulate_again(DiscAudio& audio, const cd::Toc& toc) {
    cd::CtdbAccumulator sum(toc);
    const auto tracks = toc.audio_tracks();
    s64 p = s64{toc.tracks[tracks.front()].lba} * kSectorBytes;
    std::vector<u8> buffer(256 * cd::sector_bytes);
    while (!sum.complete()) {
        if (auto ok = audio.read(p, buffer); !ok.ok()) {
            return ok.error();
        }
        sum.add(buffer);
        p += std::ssize(buffer);
    }
    return sum;
}

/// Finds the entry that matches the rip best with the syndromes: an entry with no errors first,
/// then the entry with the most confidence. Gives nothing when no entry matches.
CtdbBest best_ctdb_check(const cd::CtdbAccumulator& sum, const cd::CtdbData& ctdb) {
    CtdbBest best;
    for (const auto& e : ctdb.entries) {
        auto check = sum.check(e);
        if (!check.ok() || !check.value().found) {
            continue;
        }
        const auto& c = check.value();
        const bool better = !best || (best->second.has_errors && !c.has_errors) ||
                            (best->second.has_errors == c.has_errors && e.confidence > best->first.confidence);
        if (better) {
            best.emplace(e, c);
        }
    }
    return best;
}

/// Repairs the rip with the repair data of an entry that matches with errors: gets 4, 8, then 16
/// rows, until the repair gives the checksum of the entry. Then it changes the words of the audio.
CtdbRepairReport repair_rip(const cd::CtdbAccumulator& sum, const cd::CtdbEntry& entry, const cd::CtdbCheck& check,
                            const RipSettings& settings, const cd::Toc& toc, DiscAudio& audio) {
    CtdbRepairReport r;
    r.entry_id = entry.id;
    r.confidence = entry.confidence;
    r.shift = check.shift;
    if (!entry.has_parity || entry.parity_url.empty()) {
        r.error = "the entry has no repair data";
        return r;
    }
    const int most = entry.npar > 0 ? std::min(entry.npar, cd::ctdb_max_parity) : cd::ctdb_max_parity;
    std::optional<cd::CtdbRepair> found;
    for (int npar = std::min(4, most);; npar = std::min(npar * 2, most)) {
        auto parity = settings.ctdb_parity(entry, npar);
        if (!parity.ok()) {
            r.error = "the repair data could not be read: " + parity.error().message;
            return r;
        }
        auto repair = sum.repair(entry, check.shift, parity.value());
        if (!repair.ok()) {
            r.error = repair.error().message;
            return r;
        }
        r.npar = npar;
        if (repair.value().can_recover && repair.value().crc_ok) {
            found = std::move(repair).value();
            break;
        }
        if (npar >= most) {
            break;
        }
    }
    if (!found) {
        r.error = "too many errors for " + std::to_string(r.npar) + " rows of repair data";
        return r;
    }
    const s32 first_lba = toc.tracks[toc.audio_tracks().front()].lba;
    const s64 base = s64{first_lba} * kSectorBytes;
    for (const auto& fix : found->fixes) {
        if (auto ok = audio.add_word(base + fix.byte, fix.value); !ok.ok()) {
            r.error = ok.error().message;
            return r;
        }
    }
    r.words = found->fixes.size();
    for (const auto s : found->sectors()) {
        r.sectors.push_back(first_lba + s);
    }
    r.repaired = true;
    return r;
}

/// Makes the CTDB submission of the rip when it may go to CTDB: all tracks, all secure, not
/// repaired, and either an entry that matches with no errors or an accurate AccurateRip result.
void make_submission(RipReport& report, const cd::CtdbAccumulator& sum, const cd::CtdbData& lookup,
                     const CtdbBest& best, const RipSettings& settings, const DiscInfo& disc,
                     const AlbumMetadata& album, bool all_tracks) {
    if (!all_tracks || !sum.complete()) {
        report.ctdb_submit_note = "the rip does not have all tracks";
        return;
    }
    if (report.ctdb_repair && report.ctdb_repair->repaired) {
        report.ctdb_submit_note = "the rip was repaired";
        return;
    }
    if (!sum.has_syndromes()) {
        report.ctdb_submit_note = "the disc is too short";
        return;
    }
    if (!std::all_of(report.tracks.begin(), report.tracks.end(), [](const TrackResult& t) { return t.secure(); })) {
        report.ctdb_submit_note = "a track is not secure";
        return;
    }
    if (std::any_of(report.tracks.begin(), report.tracks.end(),
                    [](const TrackResult& t) { return t.test && !t.test->matches(); })) {
        report.ctdb_submit_note = "a test read is different from its copy";
        return;
    }
    cd::CtdbSubmitInfo info;
    info.user_id = settings.ctdb_user_id;
    info.drive_name = disc.drive.vendor.empty() ? std::string{} : cd::accuraterip_drive_name(disc.drive);
    info.barcode = disc.mcn;
    info.artist = album.artist;
    info.title = album.title;
    info.npar = cd::ctdb_max_parity;
    info.parity_file = true;
    if (best && !best->second.has_errors) {
        info.confirm_id = best->first.id;
        info.shift = best->second.shift;
    } else {
        const bool accurate = std::all_of(report.tracks.begin(), report.tracks.end(),
                                          [](const TrackResult& t) { return t.accurate && t.accurate->accurate(); });
        if (!accurate) {
            report.ctdb_submit_note = "the rip matches no CTDB entry and is not accurate in AccurateRip";
            return;
        }
    }
    auto made = sum.submission(lookup, info);
    if (!made.ok()) {
        report.ctdb_submit_note = made.error().message;
        return;
    }
    report.ctdb_submission = std::move(made).value();
}

}  // namespace dc::disc_jobs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "volume_checker.hpp"

#include "le_bytes.hpp"
#include "report_text.hpp"

#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs_reader.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace dc::fs {

namespace detail {

namespace {

/// Reads up to 8 bytes of a bitmap from a byte index as a little-endian word; bytes past the end are zeros.
u64 word_at(std::span<const u8> bitmap, usize byte) noexcept {
    std::array<u8, 8> b{};
    const usize n = std::min<usize>(8, bitmap.size() - byte);
    std::memcpy(b.data(), bitmap.data() + byte, n);
    return le64(b.data());
}

/// Tells if a bit is set; a bit past the end of the bitmap is clear.
bool bit_at(std::span<const u8> bitmap, u64 bit) noexcept {
    const u64 byte = bit / 8;
    return byte < bitmap.size() && ((bitmap[static_cast<usize>(byte)] >> (bit % 8)) & 1U) != 0;
}

/// Finds the first bit of a value in [from, to), or gives to. It reads 64 bits at a time where it can.
u64 next_bit(std::span<const u8> bitmap, u64 from, u64 to, bool value) noexcept {
    u64 bit = from;
    while (bit < to) {
        if (bit % 64 == 0 && bit / 8 < bitmap.size()) {
            u64 w = word_at(bitmap, static_cast<usize>(bit / 8));
            if (!value) {
                w = ~w;
            }
            if (w == 0) {
                bit += 64;
                continue;
            }
            const u64 at = bit + static_cast<u64>(std::countr_zero(w));
            return std::min(at, to);
        }
        if (bit / 8 >= bitmap.size()) {
            return value ? to : bit;
        }
        if (bit_at(bitmap, bit) == value) {
            return bit;
        }
        ++bit;
    }
    return to;
}

}  // namespace

/// Keeps the range when it has clusters.
void ExtentLedger::add(u64 first, u64 count, u64 owner) {
    if (count != 0) {
        extents_.push_back(LedgerExtent{first, count, owner});
    }
}

/// Sorts by the first cluster, then joins the ranges that touch or overlap into the used ranges.
void ExtentLedger::finish() {
    std::sort(extents_.begin(), extents_.end(),
              [](const LedgerExtent& a, const LedgerExtent& b) { return a.first < b.first; });
    used_.clear();
    used_clusters_ = 0;
    for (const auto& e : extents_) {
        if (!used_.empty() && e.first <= used_.back().first + used_.back().count) {
            auto& last = used_.back();
            last.count = std::max(last.first + last.count, e.first + e.count) - last.first;
        } else {
            used_.push_back(LedgerExtent{e.first, e.count, 0});
        }
    }
    for (const auto& u : used_) {
        used_clusters_ += u.count;
    }
}

/// Keeps the extent that ends last; each extent that starts before that end shares clusters with it.
void ExtentLedger::overlaps(const std::function<void(u64, u64, u64, u64)>& found) const {
    const LedgerExtent* far = nullptr;
    for (const auto& e : extents_) {
        if (far != nullptr && e.first < far->first + far->count) {
            const u64 end = std::min(e.first + e.count, far->first + far->count);
            found(far->owner, e.owner, e.first, end - e.first);
        }
        if (far == nullptr || e.first + e.count > far->first + far->count) {
            far = &e;
        }
    }
}

/// Finds the start of each run with next_bit() and its end with the opposite value.
void for_each_bit_run(std::span<const u8> bitmap, u64 from, u64 to, bool value,
                      const std::function<void(u64, u64)>& run) {
    u64 bit = from;
    while (bit < to) {
        const u64 start = next_bit(bitmap, bit, to, value);
        if (start >= to) {
            return;
        }
        const u64 end = next_bit(bitmap, start, to, !value);
        run(start, end - start);
        bit = end;
    }
}

/// Counts whole bytes with popcount and the bits of the last byte one by one.
u64 count_set_bits(std::span<const u8> bitmap, u64 bits) noexcept {
    const u64 whole = std::min<u64>(bits / 8, bitmap.size());
    u64 n = 0;
    usize i = 0;
    for (; i + 8 <= whole; i += 8) {
        n += static_cast<u64>(std::popcount(word_at(bitmap, i)));
    }
    for (; i < whole; ++i) {
        n += static_cast<u64>(std::popcount(static_cast<unsigned>(bitmap[i])));
    }
    for (u64 b = whole * 8; b < bits; ++b) {
        n += bit_at(bitmap, b) ? 1U : 0U;
    }
    return n;
}

/// Keeps the source, the options and the name.
VolumeChecker::VolumeChecker(BlockSource& source, const CheckOptions& options, std::string file_system)
    : source_(source), options_(options) {
    report_.file_system = std::move(file_system);
}

/// Runs check(), then puts the findings in the order of their level (the most serious first).
Result<ConsistencyReport> VolumeChecker::run() {
    if (auto r = check(); !r.ok()) {
        return r.error();
    }
    std::stable_sort(report_.findings.begin(), report_.findings.end(),
                     [](const Finding& a, const Finding& b) { return a.level > b.level; });
    progress(1.0);
    return std::move(report_);
}

/// Counts the code; keeps the finding while the code has fewer than the limit.
void VolumeChecker::add(FindingLevel level, std::string_view code, std::string text, u64 offset) {
    std::string key(code);
    auto it = code_index_.find(key);
    if (it == code_index_.end()) {
        it = code_index_.emplace(key, report_.counts.size()).first;
        report_.counts.emplace_back(key, 0);
    }
    u64& n = report_.counts[it->second].second;
    ++n;
    if (n <= options_.max_findings_per_code) {
        report_.findings.push_back(Finding{level, std::move(key), std::move(text), offset});
    }
}

/// Reads the flag once; a set flag marks the report.
bool VolumeChecker::stopped() {
    if (options_.cancel != nullptr && options_.cancel->load(std::memory_order_relaxed)) {
        report_.cancelled = true;
    }
    return report_.cancelled;
}

/// Calls the progress function when there is one.
void VolumeChecker::progress(f64 value) const {
    if (options_.progress) {
        options_.progress(std::clamp(value, 0.0, 1.0));
    }
}

/// Reads through BlockSource::read_bytes().
Result<void> VolumeChecker::read(u64 offset, std::span<u8> out) {
    if (offset > source_bytes() || out.size() > source_bytes() - offset) {
        return fail(ErrorCode::parse, "The volume ends before the bytes at offset " + std::to_string(offset));
    }
    return source_.read_bytes(offset, out);
}

/// Gives the blocks times the block size.
u64 VolumeChecker::source_bytes() const noexcept {
    return source_.block_count() * source_.block_size();
}

/// Finds the cross-links in the ledger, then walks the used ranges (with the reserved ranges) and the gaps between
/// them through the bitmap.
void VolumeChecker::check_allocation(ExtentLedger& ledger, std::span<const u8> bitmap, u64 clusters,
                                     const std::vector<LedgerExtent>& reserved,
                                     const std::function<std::string(u64)>& describe,
                                     const std::function<u64(u64)>& cluster_offset) {
    for (const auto& r : reserved) {
        ledger.add(r.first, r.count, ~u64{0});
    }
    ledger.finish();
    ledger.overlaps([&](u64 a, u64 b, u64 first, u64 count) {
        if (a == ~u64{0} || b == ~u64{0}) {
            const u64 owner = a == ~u64{0} ? b : a;
            add(FindingLevel::problem, "reserved-in-use",
                describe(owner) + " uses " + std::to_string(count) + " clusters from cluster " + std::to_string(first) +
                    " that the file system keeps for itself",
                cluster_offset(first));
            return;
        }
        add(FindingLevel::problem, "cross-link",
            describe(a) + " and " + describe(b) + " both use " + std::to_string(count) + " clusters from cluster " +
                std::to_string(first),
            cluster_offset(first));
    });
    u64 free_in_use = 0;
    u64 lost = 0;
    u64 at = 0;
    const auto lost_run = [&](u64 first, u64 count) {
        lost += count;
        add(FindingLevel::warning, "bitmap-lost",
            "The bitmap gives " + std::to_string(count) + " clusters from cluster " + std::to_string(first) +
                " as used, but no file uses them",
            cluster_offset(first));
    };
    for (const auto& u : ledger.used()) {
        const u64 first = std::min(u.first, clusters);
        const u64 end = std::min(u.first + u.count, clusters);
        for_each_bit_run(bitmap, at, first, true, lost_run);
        for_each_bit_run(bitmap, first, end, false, [&](u64 f, u64 count) {
            free_in_use += count;
            add(FindingLevel::problem, "bitmap-free-in-use",
                "The bitmap gives " + std::to_string(count) + " clusters from cluster " + std::to_string(f) +
                    " as free, but a file uses them: a new file can overwrite them",
                cluster_offset(f));
        });
        at = std::max(at, end);
    }
    for_each_bit_run(bitmap, at, clusters, true, lost_run);
    report_.stats.clusters = clusters;
    report_.stats.clusters_marked = count_set_bits(bitmap, clusters);
    report_.stats.clusters_found = ledger.used_clusters();
    (void)free_in_use;
}

}  // namespace detail

namespace {

/// One file system that check_volume() knows: how to find it and how to check it.
struct CheckerEntry {
    bool (*probe)(BlockSource&);                                            ///< Tells if the source has it.
    Result<ConsistencyReport> (*check)(BlockSource&, const CheckOptions&);  ///< Checks it.
};

/// The file systems with a checker.
constexpr CheckerEntry kCheckers[] = {
    {&has_ntfs, &check_ntfs},
    {&has_exfat, &check_exfat},
    {&has_fat, &check_fat},
    {&has_ext, &check_ext},
    {&has_hfsplus_volume, &check_hfsplus},
    {&has_hfs_volume, &check_hfs},
};

/// Gives a byte offset as hexadecimal text.
std::string offset_text(u64 offset) {
    return detail::hex(offset, 1);
}

}  // namespace

/// Looks for a problem among the counts: the counts keep the findings that the report drops too.
bool ConsistencyReport::clean() const noexcept {
    return count(FindingLevel::problem) == 0;
}

/// Adds the count of each code whose kept findings have the level.
u64 ConsistencyReport::count(FindingLevel level) const noexcept {
    u64 n = 0;
    for (const auto& [code, total] : counts) {
        const auto it =
            std::find_if(findings.begin(), findings.end(), [&](const Finding& f) { return f.code == code; });
        if (it != findings.end() && it->level == level) {
            n += total;
        }
    }
    return n;
}

/// Asks the probe of each checker.
bool can_check_volume(BlockSource& volume) {
    return std::any_of(std::begin(kCheckers), std::end(kCheckers),
                       [&](const CheckerEntry& c) { return c.probe(volume); });
}

/// Runs the first checker whose probe knows the source.
Result<ConsistencyReport> check_volume(BlockSource& volume, const CheckOptions& options) {
    for (const auto& c : kCheckers) {
        if (c.probe(volume)) {
            return c.check(volume, options);
        }
    }
    return fail(ErrorCode::unsupported, "No consistency check knows the file system of this volume");
}

/// Writes a heading, the statistics, then one line for each finding.
std::string consistency_report_text(const ConsistencyReport& report) {
    std::string out = report.file_system;
    if (!report.version.empty()) {
        out += " " + report.version;
    }
    if (!report.label.empty()) {
        out += " \"" + report.label + "\"";
    }
    out += "\n";
    const auto& s = report.stats;
    if (s.records != 0) {
        out += "Records: " + std::to_string(s.records) + " (" + std::to_string(s.records_in_use) + " in use)\n";
    }
    out += "Files: " + std::to_string(s.files) + ", folders: " + std::to_string(s.folders);
    if (s.index_entries != 0) {
        out += ", folder entries: " + std::to_string(s.index_entries);
    }
    out += "\n";
    out += "Clusters: " + std::to_string(s.clusters) + " of " + std::to_string(s.cluster_bytes) +
           " bytes, used in the bitmap: " + std::to_string(s.clusters_marked) +
           ", used by files: " + std::to_string(s.clusters_found) + "\n";
    out += "Problems: " + std::to_string(report.count(FindingLevel::problem)) +
           ", warnings: " + std::to_string(report.count(FindingLevel::warning)) +
           ", info: " + std::to_string(report.count(FindingLevel::info)) + "\n";
    if (report.cancelled) {
        out += "The check was cancelled before its end.\n";
    }
    for (const auto& f : report.findings) {
        out += std::string(to_string(f.level)) + "\t" + f.code + "\t" + offset_text(f.offset) + "\t" + f.text + "\n";
    }
    for (const auto& [code, total] : report.counts) {
        const auto kept = static_cast<u64>(std::count_if(report.findings.begin(), report.findings.end(),
                                                         [&](const Finding& f) { return f.code == code; }));
        if (total > kept) {
            out += "(" + std::to_string(total - kept) + " more findings of " + code + ")\n";
        }
    }
    return out;
}

/// Writes one JSON object with the facts, the statistics, the counts and the findings.
std::string consistency_report_json(const ConsistencyReport& report) {
    using detail::json_text;
    const auto& s = report.stats;
    std::string out = "{";
    out += "\"file_system\":" + json_text(report.file_system);
    out += ",\"version\":" + json_text(report.version);
    out += ",\"label\":" + json_text(report.label);
    out += ",\"clean\":" + std::string(report.clean() ? "true" : "false");
    out += ",\"cancelled\":" + std::string(report.cancelled ? "true" : "false");
    out += ",\"stats\":{\"records\":" + std::to_string(s.records) +
           ",\"records_in_use\":" + std::to_string(s.records_in_use) + ",\"files\":" + std::to_string(s.files) +
           ",\"folders\":" + std::to_string(s.folders) + ",\"index_entries\":" + std::to_string(s.index_entries) +
           ",\"clusters\":" + std::to_string(s.clusters) + ",\"cluster_bytes\":" + std::to_string(s.cluster_bytes) +
           ",\"clusters_marked\":" + std::to_string(s.clusters_marked) +
           ",\"clusters_found\":" + std::to_string(s.clusters_found) + "}";
    out += ",\"counts\":{";
    for (usize i = 0; i < report.counts.size(); ++i) {
        out += (i == 0 ? "" : ",") + json_text(report.counts[i].first) + ":" + std::to_string(report.counts[i].second);
    }
    out += "},\"findings\":[";
    for (usize i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        out += (i == 0 ? "{" : ",{");
        out += "\"level\":" + json_text(to_string(f.level)) + ",\"code\":" + json_text(f.code) +
               ",\"offset\":" + std::to_string(f.offset) + ",\"text\":" + json_text(f.text) + "}";
    }
    out += "]}";
    return out;
}

}  // namespace dc::fs

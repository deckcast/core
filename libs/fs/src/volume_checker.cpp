// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "volume_checker.hpp"

#include "le_bytes.hpp"
#include "report_text.hpp"

#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>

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

/// Walks the free runs of the bitmap, and in each run goes past the used ranges.
std::optional<u64> find_free_run(std::span<const u8> bitmap, const std::vector<LedgerExtent>& used, u64 from, u64 to,
                                 u64 count) {
    u64 bit = from;
    while (bit < to) {
        const u64 start = next_bit(bitmap, bit, to, false);
        const u64 end = next_bit(bitmap, start, to, true);
        u64 at = start;
        auto it = std::lower_bound(used.begin(), used.end(), at,
                                   [](const LedgerExtent& e, u64 v) { return e.first + e.count <= v; });
        while (at + count <= end) {
            if (it == used.end() || it->first >= at + count) {
                return at;
            }
            at = std::max(at, it->first + it->count);
            ++it;
        }
        bit = end;
    }
    return std::nullopt;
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

/// Reads through BlockSource::read_bytes(), then puts the changed sectors of the repair mode over the bytes.
Result<void> VolumeChecker::read(u64 offset, std::span<u8> out) {
    if (offset > source_bytes() || out.size() > source_bytes() - offset) {
        return fail(ErrorCode::parse, "The volume ends before the bytes at offset " + std::to_string(offset));
    }
    if (auto r = source_.read_bytes(offset, out); !r.ok()) {
        return r;
    }
    if (!patched_.empty()) {
        overlay(offset, out);
    }
    return {};
}

/// Reads whole blocks, then puts the changed sectors over them.
Result<void> VolumeChecker::PatchedView::read(u64 first, u32 count, std::span<u8> out) {
    if (auto r = checker_.source_.read(first, count, out); !r.ok()) {
        return r;
    }
    if (!checker_.patched_.empty()) {
        const u64 block = block_size();
        checker_.overlay(first * block, out.first(static_cast<usize>(count * block)));
    }
    return {};
}

/// Finds the first changed sector that can touch the read, then copies each changed sector inside the read.
void VolumeChecker::overlay(u64 offset, std::span<u8> out) const {
    const u64 block = source_.block_size();
    const u64 end = offset + out.size();
    for (auto it = patched_.lower_bound(offset / block); it != patched_.end() && it->first * block < end; ++it) {
        const u64 from = std::max(offset, it->first * block);
        const u64 to = std::min(end, (it->first + 1) * block);
        std::memcpy(out.data() + (from - offset), it->second.data() + (from - it->first * block),
                    static_cast<usize>(to - from));
    }
}

/// Keeps the action.
void VolumeChecker::fix(std::string_view code, std::string text, u64 offset) {
    actions_.push_back(RepairAction{std::string(code), std::move(text), offset});
}

/// Reads each sector of the range on its first change (with the changes before it), then puts the bytes in it.
Result<void> VolumeChecker::patch(u64 offset, std::span<const u8> bytes) {
    if (offset > source_bytes() || bytes.size() > source_bytes() - offset) {
        return fail(ErrorCode::parse, "The change at offset " + std::to_string(offset) + " is past the volume");
    }
    const u64 block = source_.block_size();
    const u64 end = offset + bytes.size();
    for (u64 sector = offset / block; sector * block < end; ++sector) {
        auto it = patched_.find(sector);
        if (it == patched_.end()) {
            std::vector<u8> data(static_cast<usize>(block));
            if (auto r = source_.read_bytes(sector * block, data); !r.ok()) {
                return r;
            }
            it = patched_.emplace(sector, std::move(data)).first;
        }
        const u64 from = std::max(offset, sector * block);
        const u64 to = std::min(end, (sector + 1) * block);
        std::memcpy(it->second.data() + (from - sector * block), bytes.data() + (from - offset),
                    static_cast<usize>(to - from));
    }
    return {};
}

/// Makes the copies in steps of 1 MiB, then joins the changed sectors that follow each other into writes of up to 1
/// MiB.
Result<u64> VolumeChecker::apply(RawDrive& drive, u64 volume_offset) {
    const u64 block = source_.block_size();
    constexpr u64 kMaxWrite = u64{1} << 20U;
    std::vector<u8> run;
    u64 copied = 0;
    for (const auto& c : copies_) {
        for (u64 done = 0; done < c.bytes; done += run.size()) {
            run.resize(static_cast<usize>(std::min(kMaxWrite, c.bytes - done)));
            if (c.fill) {
                std::fill(run.begin(), run.end(), *c.fill);
            } else if (auto r = source_.read_bytes(c.from + done, run); !r.ok()) {
                return r.error();
            }
            if (auto w = drive.write(volume_offset + c.to + done, run); !w.ok()) {
                return w.error();
            }
        }
        copied += c.bytes / block;
    }
    copies_.clear();
    run.clear();
    u64 run_first = 0;
    const auto write_run = [&]() -> Result<void> {
        if (run.empty()) {
            return {};
        }
        auto r = drive.write(volume_offset + run_first * block, run);
        run.clear();
        return r;
    };
    for (const auto& [sector, data] : patched_) {
        if (!run.empty() && (sector != run_first + run.size() / block || run.size() >= kMaxWrite)) {
            if (auto r = write_run(); !r.ok()) {
                return r.error();
            }
        }
        if (run.empty()) {
            run_first = sector;
        }
        run.insert(run.end(), data.begin(), data.end());
    }
    if (auto r = write_run(); !r.ok()) {
        return r.error();
    }
    const u64 count = patched_.size() + copied;
    patched_.clear();
    return count;
}

/// Does nothing: a checker without a repair of shared clusters keeps the finding.
void VolumeChecker::on_shared(u64 /*first_owner*/, u64 /*second_owner*/, u64 /*first*/, u64 /*count*/) {}

/// Does nothing: a checker without a repair of lost clusters keeps the finding.
void VolumeChecker::on_lost(u64 /*first*/, u64 /*count*/) {}

/// Does nothing: a checker without a repair of the bitmap keeps the finding.
void VolumeChecker::on_free_in_use(u64 /*first*/, u64 /*count*/) {}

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
        if (repairing()) {
            on_shared(a, b, first, count);
        }
        if (a == b) {  // A chain with a loop adds its clusters twice: the loop has its own finding.
            if (own_overlaps_) {
                add(FindingLevel::problem, "cross-link",
                    describe(a) + " uses " + std::to_string(count) + " clusters from cluster " + std::to_string(first) +
                        " two times",
                    cluster_offset(first));
            }
            return;
        }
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
        if (repairing()) {
            on_lost(first, count);
        }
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
            if (repairing()) {
                on_free_in_use(f, count);
            }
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

/// One file system that check_volume() knows: how to find it, how to check it and how to make its repairer.
struct CheckerEntry {
    bool (*probe)(BlockSource&);                                            ///< Tells if the source has it.
    Result<ConsistencyReport> (*check)(BlockSource&, const CheckOptions&);  ///< Checks it.
    detail::RepairerFactory repairer;  ///< Makes its checker for the repair mode, or nullptr without a repair.
};

/// The file systems with a checker. The order matters: exFAT before FAT.
constexpr CheckerEntry kCheckers[] = {
    {&has_ntfs, &check_ntfs, &detail::make_ntfs_checker},
    {&has_exfat, &check_exfat, &detail::make_exfat_checker},
    {&has_fat, &check_fat, &detail::make_fat_checker},
    {&has_ext, &check_ext, &detail::make_ext_checker},
    {&has_hfsplus_volume, &check_hfsplus, &detail::make_hfsplus_checker},
    {&has_hfs_volume, &check_hfs, nullptr},
};

/// Gives the checker entry of the file system of a source, or nullptr.
const CheckerEntry* entry_of(BlockSource& volume) {
    for (const auto& c : kCheckers) {
        if (c.probe(volume)) {
            return &c;
        }
    }
    return nullptr;
}

/// A range of a drive as a source of sectors, without a cache: the repair reads the bytes that it wrote last.
class DriveRangeSource final : public BlockSource {
public:
    /// Keeps the drive and the range, in whole sectors.
    DriveRangeSource(RawDrive& drive, u64 offset, u64 bytes) noexcept
        : drive_(drive), offset_(offset), count_(bytes / drive.sector_size()) {}
    /// Gives the sector size of the drive.
    [[nodiscard]] u32 block_size() const noexcept override { return drive_.sector_size(); }
    /// Gives the sectors of the range.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }
    /// Reads sectors of the range from the drive.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (first > count_ || count > count_ - first) {
            return fail(ErrorCode::invalid_argument, "The read is past the end of the volume");
        }
        const u64 bytes = u64{count} * drive_.sector_size();
        return drive_.read(offset_ + first * drive_.sector_size(), out.first(static_cast<usize>(bytes)));
    }

private:
    RawDrive& drive_;
    u64 offset_;
    u64 count_;
};

/// Gives a list of repair actions as a JSON array.
std::string actions_json(const std::vector<RepairAction>& actions) {
    using detail::json_text;
    std::string out = "[";
    for (usize i = 0; i < actions.size(); ++i) {
        const auto& a = actions[i];
        out += (i == 0 ? "{" : ",{");
        out += "\"code\":" + json_text(a.code) + ",\"offset\":" + std::to_string(a.offset) +
               ",\"text\":" + json_text(a.text) + "}";
    }
    return out + "]";
}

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
    return entry_of(volume) != nullptr;
}

/// Runs the first checker whose probe knows the source.
Result<ConsistencyReport> check_volume(BlockSource& volume, const CheckOptions& options) {
    const CheckerEntry* entry = entry_of(volume);
    if (entry == nullptr) {
        return fail(ErrorCode::unsupported, "No consistency check knows the file system of this volume");
    }
    return entry->check(volume, options);
}

/// The text is the same in each application.
std::string_view repair_warning_text() noexcept {
    return "This may cause data loss. A repair writes to the volume: it can cut files whose clusters are damaged or "
           "shared, delete entries and files that are not valid, move files that no folder names to lost+found or "
           "found.000, and free clusters that no file uses. Make a copy of the volume first if its data is important. "
           "Do not use the "
           "volume in another program during the repair.";
}

/// Asks the probe of the file system, then looks for its repairer.
bool can_repair_volume(BlockSource& volume) {
    const CheckerEntry* entry = entry_of(volume);
    return entry != nullptr && entry->repairer != nullptr;
}

/// Runs passes of the checker in the repair mode until a pass plans no change, then checks again.
Result<RepairReport> repair_volume(RawDrive& drive, u64 offset, u64 bytes, const RepairOptions& options) {
    if (auto r = check_raw_range(offset, bytes, drive.sector_size(), drive.size()); !r.ok()) {
        return r.error();
    }
    DriveRangeSource source(drive, offset, bytes);
    const CheckerEntry* entry = entry_of(source);
    if (entry == nullptr || entry->repairer == nullptr) {
        return fail(ErrorCode::unsupported, "No repair knows the file system of this volume");
    }
    RepairReport out;
    out.dry_run = options.dry_run;
    const u32 passes = std::max<u32>(1, options.max_passes);
    for (u32 pass = 0; pass < passes; ++pass) {
        auto checker = entry->repairer(source, options.check);
        checker->enable_repair();
        auto report = checker->run();
        if (!report.ok()) {
            return report.error();
        }
        auto actions = checker->take_actions();
        if (pass == 0) {
            out.before = report.value();
        }
        if (report.value().cancelled || actions.empty()) {
            out.after = std::move(report).value();
            return out;
        }
        ++out.passes;
        out.actions.insert(out.actions.end(), std::make_move_iterator(actions.begin()),
                           std::make_move_iterator(actions.end()));
        if (options.dry_run) {
            out.after = std::move(report).value();
            return out;
        }
        auto written = checker->apply(drive, offset);
        if (!written.ok()) {
            return written.error();
        }
        out.sectors_written += written.value();
        if (auto r = drive.flush(); !r.ok()) {
            return r.error();
        }
    }
    auto after = entry->check(source, options.check);
    if (!after.ok()) {
        return after.error();
    }
    out.after = std::move(after).value();
    return out;
}

/// Writes the changes, then the report after the repair.
std::string repair_report_text(const RepairReport& report) {
    std::string out = report.dry_run ? "Changes that a repair would make (nothing was written):\n" : "Changes:\n";
    for (const auto& a : report.actions) {
        out += a.code + "\t" + offset_text(a.offset) + "\t" + a.text + "\n";
    }
    if (report.actions.empty()) {
        out += "(none)\n";
    }
    if (!report.dry_run) {
        out += "Passes: " + std::to_string(report.passes) +
               ", sectors written: " + std::to_string(report.sectors_written) + "\n";
        out += report.repaired() ? "The volume is clean now.\n" : "The volume still has problems.\n";
    }
    out += "\n" + consistency_report_text(report.dry_run ? report.before : report.after);
    return out;
}

/// Writes one JSON object with the facts, the actions and the two reports.
std::string repair_report_json(const RepairReport& report) {
    std::string out = "{\"dry_run\":" + std::string(report.dry_run ? "true" : "false");
    out += ",\"repaired\":" + std::string(report.repaired() ? "true" : "false");
    out += ",\"passes\":" + std::to_string(report.passes);
    out += ",\"sectors_written\":" + std::to_string(report.sectors_written);
    out += ",\"actions\":" + actions_json(report.actions);
    out += ",\"before\":" + consistency_report_json(report.before);
    out += ",\"after\":" + consistency_report_json(report.after);
    return out + "}";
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

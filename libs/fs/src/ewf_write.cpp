// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ewf_internal.hpp"
#include "ewf_writer.hpp"
#include "le_bytes.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/ewf.hpp>

#include <algorithm>
#include <cstring>

namespace dc::fs::ewf {

namespace {

/// The bytes that the end of a segment needs after the last chunk: the table, its copy and a next section, with
/// room for the end sections of the last segment.
constexpr u64 kSegmentReserve = 64U * 1024U;

/// Rounds up to a multiple of 16.
constexpr u64 align16(u64 v) noexcept {
    return (v + 15U) & ~u64{15};
}

/// Gives the zlib level of a compression.
int zlib_level(EwfCompression c) noexcept {
    return c == EwfCompression::best ? 9 : 1;
}

/// Gives the version 1 compression level of the volume section.
u8 volume_level(EwfCompression c) noexcept {
    return c == EwfCompression::none ? 0 : (c == EwfCompression::fast ? 1 : 2);
}

}  // namespace

/// Keeps the options and the paths.
Writer::Writer(const std::filesystem::path& stem, const WriterSetup& setup) : setup_(setup), first_(stem) {}

/// Removes the temporary files of a write that did not end.
Writer::~Writer() {
    if (!done_) {
        out_.close();
        std::error_code ignored;
        for (const auto& t : temps_) {
            std::filesystem::remove(t, ignored);
        }
    }
}

/// Gives the path of a segment file.
std::filesystem::path Writer::segment_path(usize number) const {
    auto p = first_;
    p += path_from_utf8(ewf_segment_extension(number, setup_.version, setup_.logical));
    return p;
}

/// Writes bytes at the end of the open segment file.
Result<void> Writer::put(std::span<const u8> bytes) {
    out_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out_) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temps_.back()));
    }
    offset_ += bytes.size();
    return {};
}

/// Writes bytes at an earlier offset of the open segment file and comes back to the end.
Result<void> Writer::patch(u64 at, std::span<const u8> bytes) {
    out_.seekp(static_cast<std::streamoff>(at));
    out_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out_.seekp(static_cast<std::streamoff>(offset_));
    if (!out_) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temps_.back()));
    }
    return {};
}

/// Makes a version 1 section descriptor.
std::array<u8, kDescriptor1Bytes> Writer::descriptor1(std::string_view type, u64 at, u64 data_bytes, bool self) {
    std::array<u8, kDescriptor1Bytes> d{};
    std::memcpy(d.data(), type.data(), std::min<usize>(type.size(), 16));
    put_le64(d.data() + 16, self ? at : at + kDescriptor1Bytes + data_bytes);
    put_le64(d.data() + 24, self ? 0 : kDescriptor1Bytes + data_bytes);
    put_le32(d.data() + 72, adler32(std::span<const u8>(d).first(72)));
    return d;
}

/// Writes a version 1 section: the descriptor, then the data.
Result<void> Writer::section1(std::string_view type, std::span<const u8> data) {
    const auto d = descriptor1(type, offset_, data.size(), false);
    if (auto r = put(d); !r.ok()) {
        return r;
    }
    return put(data);
}

/// Writes a version 2 section: the data with its padding, then the descriptor.
Result<void> Writer::section2(u32 type, std::span<const u8> data) {
    const u64 padded = align16(data.size());
    const u32 padding = static_cast<u32>(padded - data.size());
    if (auto r = put(data); !r.ok()) {
        return r;
    }
    const std::array<u8, 16> zeros{};
    if (auto r = put(std::span<const u8>(zeros).first(padding)); !r.ok()) {
        return r;
    }
    return descriptor2(type, padded, padding);
}

/// Writes a version 2 descriptor after data of data_bytes (with padding) at the end of the file.
Result<void> Writer::descriptor2(u32 type, u64 data_bytes, u32 padding) {
    std::array<u8, kDescriptor2Bytes> d{};
    put_le32(d.data(), type);
    put_le32(d.data() + 4, 0);
    put_le64(d.data() + 8, previous_);
    put_le64(d.data() + 16, data_bytes);
    put_le32(d.data() + 24, static_cast<u32>(kDescriptor2Bytes));
    put_le32(d.data() + 28, padding);
    put_le32(d.data() + 60, adler32(std::span<const u8>(d).first(60)));
    previous_ = offset_;
    return put(d);
}

/// Gives the version 1 volume section data.
std::vector<u8> Writer::volume_data() const {
    std::vector<u8> v(kVolumeBytes);
    v[0] = static_cast<u8>(setup_.media);
    put_le32(v.data() + 4, setup_.logical ? 0 : static_cast<u32>(std::min<u64>(setup_.chunks, 0xFFFFFFFFU)));
    put_le32(v.data() + 8, setup_.sectors_per_chunk);
    put_le32(v.data() + 12, setup_.bytes_per_sector);
    put_le64(v.data() + 16, setup_.sectors);
    v[36] = static_cast<u8>(0x01U | (setup_.physical ? 0x02U : 0U));
    v[52] = volume_level(setup_.compression);
    put_le32(v.data() + 56, setup_.sectors_per_chunk);
    std::copy(set_id_.begin(), set_id_.end(), v.begin() + 64);
    put_le32(v.data() + 1048, adler32(std::span<const u8>(v).first(1048)));
    return v;
}

/// Gives the header2 text of EnCase 5 to 7 (UTF-16 with a byte order mark; the categories main, srce and sub),
/// compressed with zlib.
Result<std::vector<u8>> Writer::header2_data() const {
    const auto& c = setup_.info;
    const std::string text = "3\nmain\na\tc\tn\te\tt\tmd\tsn\tav\tov\tm\tu\tp\tdc\n" + c.description + "\t" +
                             c.case_number + "\t" + c.evidence_number + "\t" + c.examiner + "\t" + c.notes + "\t" +
                             c.model + "\t" + c.serial + "\t" + c.app_version + "\t" + c.os + "\t" +
                             std::to_string(acquired_) + "\t" + std::to_string(system_) + "\t0\t\n\n" +
                             "srce\n0\t1\np\tn\tid\tev\ttb\tlo\tpo\tah\tgu\taq\n0\t0\n\t\t\t\t\t-1\t-1\t\t\t\n\n" +
                             "sub\n0\t1\np\tn\tid\tnu\tco\tgu\n0\t0\n\t\t\t\t1\t\n\n";
    std::vector<u8> utf16{0xFF, 0xFE};
    const auto body = utf8_to_utf16le(text);
    utf16.insert(utf16.end(), body.begin(), body.end());
    return deflate(utf16, 9);
}

/// Gives the header text (8-bit, CR LF), compressed with zlib. Characters outside ASCII become "?".
Result<std::vector<u8>> Writer::header_data() const {
    const auto& c = setup_.info;
    const auto ascii = [](const std::string& s) {
        std::string out;
        for (const char ch : s) {
            const auto u = static_cast<u8>(ch);
            if (u < 0x80U) {
                out.push_back(ch);
            } else if ((u & 0xC0U) != 0x80U) {
                out.push_back('?');
            }
        }
        return out;
    };
    const std::string text = "1\r\nmain\r\nc\tn\ta\te\tt\tav\tov\tm\tu\tp\r\n" + ascii(c.case_number) + "\t" +
                             ascii(c.evidence_number) + "\t" + ascii(c.description) + "\t" + ascii(c.examiner) + "\t" +
                             ascii(c.notes) + "\t" + ascii(c.app_version) + "\t" + ascii(c.os) + "\t" +
                             header_date(acquired_) + "\t" + header_date(system_) + "\t0\r\n\r\n";
    return deflate(std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()), 9);
}

/// Gives a serialized object of EWF2 (UTF-16 with a byte order mark, compressed with zlib).
Result<std::vector<u8>> Writer::object_data(std::string_view tags, std::string_view values) {
    const std::string text = "1\nmain\n" + std::string(tags) + "\n" + std::string(values) + "\n\n";
    std::vector<u8> utf16{0xFF, 0xFE};
    const auto body = utf8_to_utf16le(text);
    utf16.insert(utf16.end(), body.begin(), body.end());
    return deflate(utf16, 9);
}

/// Opens the next segment file and writes its file header and its first sections.
Result<void> Writer::open_segment() {
    ++segment_;
    const auto path = segment_path(segment_);
    if (path_to_utf8(path.extension()).empty() ||
        ewf_segment_extension(segment_, setup_.version, setup_.logical).empty()) {
        return fail(ErrorCode::invalid_argument, "The EWF image needs too many segment files: use larger segments");
    }
    auto temp = path;
    temp += ".part";
    finals_.push_back(path);
    temps_.push_back(temp);
    out_.close();
    out_.clear();
    out_.open(temp, std::ios::binary | std::ios::trunc);
    if (!out_) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
    }
    offset_ = 0;
    previous_ = 0;
    if (setup_.version == 1) {
        std::array<u8, kHeader1Bytes> h{};
        const auto& sig = setup_.logical ? kLvf1 : kEvf1;
        std::copy(sig.begin(), sig.end(), h.begin());
        h[8] = 0x01;
        put_le16(h.data() + 9, static_cast<u16>(segment_));
        if (auto r = put(h); !r.ok()) {
            return r;
        }
        if (segment_ == 1) {
            auto h2 = header2_data();
            auto h1 = header_data();
            if (!h2.ok()) {
                return h2.error();
            }
            if (!h1.ok()) {
                return h1.error();
            }
            for (int i = 0; i < 2; ++i) {
                if (auto r = section1("header2", h2.value()); !r.ok()) {
                    return r;
                }
            }
            if (auto r = section1("header", h1.value()); !r.ok()) {
                return r;
            }
            return section1("volume", volume_data());
        }
        return section1("data", volume_data());
    }
    std::array<u8, kHeader2Bytes> h{};
    const auto& sig = setup_.logical ? kLef2 : kEvf2;
    std::copy(sig.begin(), sig.end(), h.begin());
    h[8] = 2;
    h[9] = 1;
    put_le16(h.data() + 10, 1);  // zlib
    put_le32(h.data() + 12, static_cast<u32>(segment_));
    std::copy(set_id_.begin(), set_id_.end(), h.begin() + 16);
    if (auto r = put(h); !r.ok()) {
        return r;
    }
    const auto& c = setup_.info;
    const char dt = setup_.media == EwfMedia::optical     ? 'c'
                    : setup_.media == EwfMedia::removable ? 'r'
                    : setup_.media == EwfMedia::memory    ? 'm'
                    : setup_.logical                      ? 'l'
                                                          : 'f';
    auto device = object_data("sn\tmd\tlb\tts\ths\tdc\tdt\tpid\trs\tls\tbp\tph",
                              c.serial + "\t" + c.model + "\t" + c.label + "\t" + std::to_string(setup_.sectors) +
                                  "\t\t\t" + std::string(1, dt) + "\t\t\t\t" + std::to_string(setup_.bytes_per_sector) +
                                  "\t" + (setup_.physical ? "1" : ""));
    if (!device.ok()) {
        return device.error();
    }
    if (auto r = section2(kDeviceInfo, device.value()); !r.ok()) {
        return r;
    }
    auto case_data = object_data(
        "nm\tcn\ten\tex\tnt\tav\tos\ttt\tat\ttb\tcp\tsb\tgr\twb",
        c.description + "\t" + c.case_number + "\t" + c.evidence_number + "\t" + c.examiner + "\t" + c.notes + "\t" +
            c.app_version + "\t" + c.os + "\t" + std::to_string(acquired_) + "\t" + std::to_string(system_) + "\t" +
            std::to_string(setup_.chunks) + "\t1\t" + std::to_string(setup_.sectors_per_chunk) + "\t" +
            std::to_string(setup_.sectors_per_chunk) + "\t");
    if (!case_data.ok()) {
        return case_data.error();
    }
    return section2(kCaseData, case_data.value());
}

/// Starts the file set: the identifier, the dates and the first segment.
Result<void> Writer::start() {
    if (setup_.compression != EwfCompression::none && !have_zlib()) {
        return fail(ErrorCode::unsupported, "This build has no zlib to write compressed EWF images");
    }
    set_id_ = random_guid();
    const s64 now = now_seconds();
    acquired_ = parse_int(setup_.info.acquired, now);
    system_ = parse_int(setup_.info.system_date, now);
    return open_segment();
}

/// Starts a group of chunks: the descriptor of a version 1 sectors section, to be patched when the group ends.
Result<void> Writer::open_group() {
    group_start_ = offset_;
    group_first_ = chunks_written_;
    entries_.clear();
    if (setup_.version == 1) {
        const std::array<u8, kDescriptor1Bytes> blank{};
        return put(blank);
    }
    return {};
}

/// Ends a group: the sectors section descriptor and the table (version 1: table and table2).
Result<void> Writer::close_group() {
    if (!group_open_) {
        return {};
    }
    group_open_ = false;
    const u32 count = static_cast<u32>(entries_.size());
    if (setup_.version == 1) {
        if (auto r = patch(group_start_,
                           descriptor1("sectors", group_start_, offset_ - group_start_ - kDescriptor1Bytes, false));
            !r.ok()) {
            return r;
        }
        std::vector<u8> t(24 + usize{count} * 4 + 4);
        put_le32(t.data(), count);
        put_le64(t.data() + 8, group_start_);
        put_le32(t.data() + 20, adler32(std::span<const u8>(t).first(20)));
        for (u32 i = 0; i < count; ++i) {
            const auto& e = entries_[i];
            put_le32(t.data() + 24 + usize{i} * 4,
                     static_cast<u32>(e.offset - group_start_) | (e.compressed ? 0x80000000U : 0U));
        }
        put_le32(t.data() + 24 + usize{count} * 4, adler32(std::span<const u8>(t).subspan(24, usize{count} * 4)));
        if (auto r = section1("table", t); !r.ok()) {
            return r;
        }
        return section1("table2", t);
    }
    // EWF2: the sector data section ends here; then the sector table section.
    const u64 data_bytes = offset_ - group_start_;
    if (auto r = descriptor2(kSectorData, data_bytes, 0); !r.ok()) {
        return r;
    }
    std::vector<u8> t(32 + usize{count} * 16 + 16);
    put_le64(t.data(), group_first_);
    put_le32(t.data() + 8, count);
    put_le32(t.data() + 16, adler32(std::span<const u8>(t).first(16)));
    for (u32 i = 0; i < count; ++i) {
        const auto& e = entries_[i];
        u8* p = t.data() + 32 + usize{i} * 16;
        put_le64(p, e.offset);
        put_le32(p + 8, e.size);
        put_le32(p + 12, e.compressed ? kCompressed : kChecksummed);
    }
    put_le32(t.data() + 32 + usize{count} * 16, adler32(std::span<const u8>(t).subspan(32, usize{count} * 16)));
    return section2(kSectorTable, std::span<const u8>(t).first(t.size() - 12));
}

/// Compresses a chunk when that makes it smaller, and writes it into the current group.
Result<void> Writer::add_chunk(std::span<const u8> data) {
    // A new segment when this one is full; a new group when the table is full.
    const u64 worst = data.size() + 16 + kSegmentReserve;
    if (group_open_ && (offset_ + worst > setup_.segment_bytes)) {
        if (auto r = close_group(); !r.ok()) {
            return r;
        }
        if (setup_.version == 1) {
            const auto d = descriptor1("next", offset_, 0, true);
            if (auto r = put(d); !r.ok()) {
                return r;
            }
        } else {
            if (auto r = descriptor2(kNext, 0, 0); !r.ok()) {
                return r;
            }
        }
        if (auto r = open_segment(); !r.ok()) {
            return r;
        }
    }
    if (group_open_ && (entries_.size() >= (setup_.version == 1 ? kTableEntries1 : 65534U) ||
                        offset_ - group_start_ + worst >= 0x7FFFFFFFU)) {
        if (auto r = close_group(); !r.ok()) {
            return r;
        }
    }
    if (!group_open_) {
        if (auto r = open_group(); !r.ok()) {
            return r;
        }
        group_open_ = true;
    }
    Entry e;
    e.offset = offset_;
    if (setup_.compression != EwfCompression::none) {
        auto packed = deflate(data, zlib_level(setup_.compression));
        if (!packed.ok()) {
            return packed.error();
        }
        if (packed.value().size() < data.size()) {
            e.compressed = true;
            e.size = static_cast<u32>(packed.value().size());
            if (auto r = put(packed.value()); !r.ok()) {
                return r;
            }
        }
    }
    if (!e.compressed) {
        std::array<u8, 4> sum{};
        put_le32(sum.data(), adler32(data));
        if (auto r = put(data); !r.ok()) {
            return r;
        }
        if (auto r = put(sum); !r.ok()) {
            return r;
        }
        e.size = static_cast<u32>(data.size() + 4);
    }
    if (setup_.version == 2 && (offset_ % 16) != 0) {
        const std::array<u8, 16> zeros{};
        if (auto r = put(std::span<const u8>(zeros).first(16 - (offset_ % 16))); !r.ok()) {
            return r;
        }
    }
    entries_.push_back(e);
    ++chunks_written_;
    return {};
}

/// Writes the end sections of the last segment and renames the files.
Result<std::vector<std::filesystem::path>> Writer::finish(const std::array<u8, 16>& md5, const std::array<u8, 20>& sha1,
                                                          std::span<const u8> ltree) {
    if (auto r = close_group(); !r.ok()) {
        return r.error();
    }
    if (setup_.version == 1) {
        if (!ltree.empty()) {
            if (auto r = section1("ltree", ltree); !r.ok()) {
                return r.error();
            }
        }
        if (segment_ == 1) {
            if (auto r = section1("data", volume_data()); !r.ok()) {
                return r.error();
            }
        }
        if (!setup_.errors.empty()) {
            std::vector<u8> e(520 + setup_.errors.size() * 8 + 4);
            put_le32(e.data(), static_cast<u32>(setup_.errors.size()));
            put_le32(e.data() + 516, adler32(std::span<const u8>(e).first(516)));
            for (usize i = 0; i < setup_.errors.size(); ++i) {
                put_le32(e.data() + 520 + i * 8, static_cast<u32>(setup_.errors[i].first));
                put_le32(e.data() + 524 + i * 8, static_cast<u32>(setup_.errors[i].count));
            }
            put_le32(e.data() + 520 + setup_.errors.size() * 8,
                     adler32(std::span<const u8>(e).subspan(520, setup_.errors.size() * 8)));
            if (auto r = section1("error2", e); !r.ok()) {
                return r.error();
            }
        }
        std::array<u8, 80> digest{};
        std::copy(md5.begin(), md5.end(), digest.begin());
        std::copy(sha1.begin(), sha1.end(), digest.begin() + 16);
        put_le32(digest.data() + 76, adler32(std::span<const u8>(digest).first(76)));
        if (auto r = section1("digest", digest); !r.ok()) {
            return r.error();
        }
        std::array<u8, 36> hash{};
        std::copy(md5.begin(), md5.end(), hash.begin());
        put_le32(hash.data() + 32, adler32(std::span<const u8>(hash).first(32)));
        if (auto r = section1("hash", hash); !r.ok()) {
            return r.error();
        }
        if (auto r = put(descriptor1("done", offset_, 0, true)); !r.ok()) {
            return r.error();
        }
    } else {
        if (!setup_.errors.empty()) {
            std::vector<u8> e(32 + setup_.errors.size() * 16 + 4);
            put_le32(e.data(), static_cast<u32>(setup_.errors.size()));
            put_le32(e.data() + 16, adler32(std::span<const u8>(e).first(16)));
            for (usize i = 0; i < setup_.errors.size(); ++i) {
                put_le64(e.data() + 32 + i * 16, setup_.errors[i].first);
                put_le32(e.data() + 40 + i * 16, static_cast<u32>(setup_.errors[i].count));
            }
            put_le32(e.data() + 32 + setup_.errors.size() * 16,
                     adler32(std::span<const u8>(e).subspan(32, setup_.errors.size() * 16)));
            if (auto r = section2(kErrorTable, e); !r.ok()) {
                return r.error();
            }
        }
        std::array<u8, 20> m{};
        std::copy(md5.begin(), md5.end(), m.begin());
        put_le32(m.data() + 16, adler32(std::span<const u8>(m).first(16)));
        if (auto r = section2(kMd5Hash, m); !r.ok()) {
            return r.error();
        }
        std::array<u8, 24> s{};
        std::copy(sha1.begin(), sha1.end(), s.begin());
        put_le32(s.data() + 20, adler32(std::span<const u8>(s).first(20)));
        if (auto r = section2(kSha1Hash, s); !r.ok()) {
            return r.error();
        }
        if (auto r = descriptor2(kDone, 0, 0); !r.ok()) {
            return r.error();
        }
    }
    out_.close();
    if (!out_) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temps_.back()));
    }
    for (usize i = 0; i < temps_.size(); ++i) {
        std::error_code ec;
        std::filesystem::rename(temps_[i], finals_[i], ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temps_[i]) + ": " + ec.message());
        }
    }
    // Remove segment files of an earlier, longer image of the same name.
    for (usize n = finals_.size() + 1;; ++n) {
        const auto old = segment_path(n);
        std::error_code ec;
        if (ewf_segment_extension(n, setup_.version, setup_.logical).empty() || !std::filesystem::remove(old, ec)) {
            break;
        }
    }
    done_ = true;
    return finals_;
}

}  // namespace dc::fs::ewf

namespace dc::fs {

using detail::put_le16;
using detail::put_le32;
using detail::put_le64;

/// Reads the source in chunks, hashes it and gives each chunk to the segment writer.
Result<EwfWriteReport> write_ewf(const std::filesystem::path& first, BlockSource& source,
                                 const EwfWriteOptions& options, const std::function<void(f64)>& progress,
                                 const std::atomic<bool>* cancel) {
    const u32 bs = source.block_size();
    if (bs == 0 || options.chunk_bytes == 0 || options.chunk_bytes % bs != 0 || options.chunk_bytes > (16U << 20U)) {
        return fail(ErrorCode::invalid_argument, "The chunk size must be a multiple of the block size");
    }
    if (options.version != 1 && options.version != 2) {
        return fail(ErrorCode::invalid_argument, "The EWF version must be 1 or 2");
    }
    if (options.segment_bytes < (1U << 20U)) {
        return fail(ErrorCode::invalid_argument, "A segment file must be at least 1 MiB");
    }
    ewf::WriterSetup setup;
    setup.version = options.version;
    setup.compression = options.compression;
    setup.segment_bytes = options.segment_bytes;
    setup.media = options.media;
    setup.physical = options.physical;
    setup.info = options.info;
    setup.errors = options.errors;
    setup.bytes_per_sector = bs;
    setup.sectors_per_chunk = options.chunk_bytes / bs;
    setup.sectors = source.block_count();
    const u64 media_bytes = source.block_count() * bs;
    setup.chunks = (media_bytes + options.chunk_bytes - 1) / options.chunk_bytes;
    auto stem = first;
    stem.replace_extension();
    ewf::Writer writer(stem, setup);
    if (auto r = writer.start(); !r.ok()) {
        return r.error();
    }
    EwfWriteReport report;
    report.media_bytes = media_bytes;
    Md5 md5;
    Sha1 sha1;
    std::vector<u8> chunk(options.chunk_bytes);
    for (u64 c = 0; c < setup.chunks; ++c) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The write was stopped");
        }
        const u64 first_block = c * setup.sectors_per_chunk;
        const u32 blocks = static_cast<u32>(std::min<u64>(setup.sectors_per_chunk, setup.sectors - first_block));
        const auto data = std::span<u8>(chunk).first(usize{blocks} * bs);
        if (auto r = source.read(first_block, blocks, data); !r.ok()) {
            return r.error();
        }
        md5.update(data);
        sha1.update(data);
        if (auto r = writer.add_chunk(data); !r.ok()) {
            return r.error();
        }
        if (progress && (c % 32 == 0)) {
            progress(static_cast<f64>(c) / static_cast<f64>(setup.chunks));
        }
    }
    report.chunks = setup.chunks;
    report.md5 = md5.finish();
    report.sha1 = sha1.finish();
    auto files = writer.finish(report.md5, report.sha1, {});
    if (!files.ok()) {
        return files.error();
    }
    report.files = std::move(files.value());
    if (progress) {
        progress(1.0);
    }
    return report;
}

/// Finds the first data track and writes its user data with the optical media type.
Result<EwfWriteReport> write_ewf(const std::filesystem::path& first, DiscImage& image, EwfWriteOptions options,
                                 const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode == TrackMode::audio) {
            continue;
        }
        auto track = image.track_source(i);
        if (!track.ok()) {
            return track.error();
        }
        options.media = EwfMedia::optical;
        if (options.chunk_bytes % kUserSectorBytes != 0) {
            options.chunk_bytes = 32768;
        }
        return write_ewf(first, *track.value(), options, progress, cancel);
    }
    return fail(ErrorCode::invalid_argument, "The disc image has no data track");
}

}  // namespace dc::fs

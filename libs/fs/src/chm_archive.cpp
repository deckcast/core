// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The CHM reader (Microsoft Compiled HTML Help, the ITSF format), from the public format description "Microsoft's HTML
// Help (.chm) format" of Matthew T. Russotto and the "Unofficial (Preliminary) HTML Help Specification" pages. The LZX
// data of the "MSCompressed" section is decoded by lzx.cpp. No reader source code was read.

#include "archive_internal.hpp"
#include "image_io.hpp"
#include "lzx.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The bytes of the version 2 and the version 3 ITSF headers.
constexpr usize kHeaderV2 = 0x58;
/// The bytes of the version 3 header, which adds the offset of the content.
constexpr usize kHeaderV3 = 0x60;
/// The bytes before the entries of a PMGL chunk.
constexpr usize kChunkHeader = 0x14;
/// The largest system file (control data and reset table) that the reader keeps in memory.
constexpr u64 kMaxSystemFile = u64{16} << 20;
/// The largest reset interval that the reader decodes at one time.
constexpr u64 kMaxInterval = u64{64} << 20;
/// No interval.
constexpr u64 kNone = ~u64{0};

/// The names of the system files of the "MSCompressed" section.
constexpr const char* kContent = "::DataSpace/Storage/MSCompressed/Content";
/// The control data of the section: the reset interval and the window size.
constexpr const char* kControl = "::DataSpace/Storage/MSCompressed/ControlData";
/// The reset table of the section: the compressed offset of each frame.
constexpr const char* kResetTable =
    "::DataSpace/Storage/MSCompressed/Transform/{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}/InstanceData/ResetTable";

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

/// Reads a little-endian 64-bit value.
u64 le64(const u8* p) noexcept {
    return static_cast<u64>(le32(p)) | (static_cast<u64>(le32(p + 4)) << 32);
}

/// Gives a parse error for a damaged CHM file.
Error bad_chm(const std::string& what) {
    return Error{ErrorCode::parse, "The CHM file is damaged: " + what};
}

/// Reads an ENCINT (7 bits in each byte, the most significant group first; the top bit tells that more bytes follow)
/// at an index, and moves the index past it. Gives false at the end of the bytes or for a value of more than 64 bits.
bool encint(std::span<const u8> bytes, usize& at, u64& value) noexcept {
    value = 0;
    for (usize n = 0; n < 10; ++n) {
        if (at >= bytes.size() || (value >> 57) != 0) {
            return false;
        }
        const u8 b = bytes[at++];
        value = (value << 7) | (b & 0x7FU);
        if ((b & 0x80U) == 0) {
            return true;
        }
    }
    return false;
}

/// Where the data of a file is: its section, and its offset and length in the section.
struct ChmFile {
    u64 section{0};  ///< 0 for the uncompressed section, 1 for "MSCompressed".
    u64 offset{0};   ///< The offset in the section.
    u64 length{0};   ///< The bytes of the file.
};

/// A CHM file as an archive: the files of its directory, and the data of each file.
class ChmArchive final : public Archive {
public:
    /// Reads the headers and the directory.
    static Result<std::unique_ptr<Archive>> open(std::unique_ptr<RandomFile> file, const ArchiveOptions& options) {
        auto out = std::unique_ptr<ChmArchive>(new ChmArchive(std::move(file), options));
        if (auto ok = out->load(); !ok) {
            return ok.error();
        }
        const auto moved = out->finish_entries();
        std::vector<ChmFile> data(out->entries_.size());
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] < data.size()) {
                data[moved[i]] = out->data_[i];
            }
        }
        out->data_ = std::move(data);
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads from the uncompressed section, or from the decoded frames of the compressed section.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size() || entries_[index].folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of the CHM file");
        }
        const ChmFile& f = data_[index];
        if (fork != ArchiveFork::data || offset >= f.length || out.empty()) {
            return usize{0};
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), f.length - offset));
        out = out.first(n);
        if (f.section == 0) {
            if (auto ok = read_plain(f, offset, out); !ok) {
                return ok.error();
            }
            return n;
        }
        if (f.section != 1) {
            return fail(ErrorCode::unsupported, "The file is in a CHM section that the reader does not know");
        }
        if (auto ok = read_compressed(f.offset + offset, out); !ok) {
            return ok.error();
        }
        return n;
    }

private:
    /// Keeps the file.
    ChmArchive(std::unique_ptr<RandomFile> file, const ArchiveOptions& options)
        : file_(std::move(file)), options_(options) {}

    /// Reads the ITSF header, the ITSP header of the directory and the PMGL chunks with the file entries.
    Result<void> load() {
        std::array<u8, kHeaderV3> h{};
        if (file_->size() < kHeaderV2) {
            return fail(ErrorCode::parse, "The file is too small for a CHM file");
        }
        if (auto ok = file_->read_padded(0, h); !ok) {
            return ok.error();
        }
        if (h[0] != 'I' || h[1] != 'T' || h[2] != 'S' || h[3] != 'F') {
            return fail(ErrorCode::parse, "The file is not a CHM file");
        }
        const u32 version = le32(&h[4]);
        if (version != 2 && version != 3) {
            return fail(ErrorCode::unsupported,
                        "The CHM file has version " + std::to_string(version) + ", and only 2 and 3 are read");
        }
        const u64 dir = le64(&h[0x48]);
        const u64 dir_size = le64(&h[0x50]);
        if (dir > file_->size() || dir_size > file_->size() - dir || dir_size < 0x54) {
            return bad_chm("the directory is outside the file");
        }
        content_ = dir + dir_size;
        if (version == 3 && le32(&h[8]) >= kHeaderV3) {
            content_ = le64(&h[0x58]);
        }
        std::vector<u8> d(static_cast<usize>(dir_size));
        if (auto ok = file_->read(dir, d); !ok) {
            return ok.error();
        }
        if (d[0] != 'I' || d[1] != 'T' || d[2] != 'S' || d[3] != 'P') {
            return bad_chm("the directory has no ITSP header");
        }
        const u64 header = le32(&d[8]);
        const u64 chunk = le32(&d[0x10]);
        const u64 chunks = le32(&d[0x2C]);
        if (header > dir_size || chunk <= kChunkHeader || chunk > (u64{1} << 20) ||
            chunks > (dir_size - header) / chunk) {
            return bad_chm("the directory chunks are outside the directory");
        }
        info_.format = ArchiveFormat::chm;
        for (u64 c = 0; c < chunks; ++c) {
            const std::span<const u8> bytes(d.data() + header + c * chunk, static_cast<usize>(chunk));
            if (bytes[0] != 'P' || bytes[1] != 'M' || bytes[2] != 'G' || bytes[3] != 'L') {
                continue;  // An index chunk (PMGI); the listing chunks have all names.
            }
            if (auto ok = load_chunk(bytes); !ok) {
                return ok;
            }
        }
        if (compressed_) {
            info_.filters.emplace_back("LZX");
        }
        return {};
    }

    /// Reads the entries of a PMGL chunk: the name, the section, the offset and the length of each file.
    Result<void> load_chunk(std::span<const u8> bytes) {
        const u64 free = le32(&bytes[4]);
        if (free > bytes.size() - kChunkHeader) {
            return bad_chm("a directory chunk has a wrong free space");
        }
        const usize end = bytes.size() - static_cast<usize>(free);
        usize at = kChunkHeader;
        while (at < end) {
            u64 name_size = 0;
            if (!encint(bytes, at, name_size) || name_size > end - at) {
                return bad_chm("a directory entry goes past the end of its chunk");
            }
            std::string name(reinterpret_cast<const char*>(bytes.data() + at), static_cast<usize>(name_size));
            at += static_cast<usize>(name_size);
            ChmFile f;
            if (!encint(bytes, at, f.section) || !encint(bytes, at, f.offset) || !encint(bytes, at, f.length) ||
                at > end) {
                return bad_chm("a directory entry goes past the end of its chunk");
            }
            if (name.starts_with("::")) {
                system_[name] = f;
                continue;
            }
            if (entries_.size() >= options_.max_entries) {
                return fail(ErrorCode::parse, "The CHM file has more entries than the limit");
            }
            const bool folder = name.ends_with('/');
            while (!name.empty() && name.front() == '/') {
                name.erase(name.begin());
            }
            while (!name.empty() && name.back() == '/') {
                name.pop_back();
            }
            if (name.empty()) {
                continue;
            }
            ArchiveEntry e;
            e.path = std::move(name);
            e.folder = folder;
            e.size = folder ? 0 : f.length;
            entries_.push_back(std::move(e));
            data_.push_back(f);
            compressed_ = compressed_ || (f.section == 1 && !folder);
        }
        return {};
    }

    /// Reads bytes of a file of the uncompressed section (section 0).
    Result<void> read_plain(const ChmFile& f, u64 offset, std::span<u8> out) {
        const u64 at = content_ + f.offset + offset;
        if (at < content_ || at > file_->size() || out.size() > file_->size() - at) {
            return bad_chm("a file is outside the CHM file");
        }
        return file_->read(at, out);
    }

    /// Reads a whole system file of the uncompressed section.
    Result<std::vector<u8>> system_file(const char* name, usize least) {
        const auto it = system_.find(name);
        if (it == system_.end() || it->second.section != 0) {
            return bad_chm(std::string("the system file ") + name + " is not there");
        }
        if (it->second.length < least || it->second.length > kMaxSystemFile) {
            return bad_chm(std::string("the system file ") + name + " has a wrong size");
        }
        std::vector<u8> bytes(static_cast<usize>(it->second.length));
        if (auto ok = read_plain(it->second, 0, bytes); !ok) {
            return ok.error();
        }
        return bytes;
    }

    /// Reads the control data and the reset table of the compressed section, and makes the LZX decoder.
    Result<void> load_section() {
        if (decoder_) {
            return {};
        }
        auto control = system_file(kControl, 0x18);
        if (!control) {
            return control.error();
        }
        const std::vector<u8>& c = control.value();
        if (c[4] != 'L' || c[5] != 'Z' || c[6] != 'X' || c[7] != 'C') {
            return fail(ErrorCode::unsupported, "The compressed section of the CHM file does not use LZX");
        }
        // Version 2 gives the reset interval and the window size in 32 KB units; version 1 gives them in bytes.
        const u64 unit = le32(&c[8]) >= 2 ? kLzxFrame : 1;
        const u64 interval = le32(&c[0x0C]) * unit;
        const u64 window = le32(&c[0x10]) * unit;
        unsigned window_bits = 15;
        while (window_bits < 21 && (u64{1} << window_bits) < window) {
            ++window_bits;
        }
        if (window != (u64{1} << window_bits) || interval == 0 || interval % kLzxFrame != 0 ||
            interval > kMaxInterval) {
            return bad_chm("the LZX window size or reset interval is not valid");
        }
        auto table = system_file(kResetTable, 0x28);
        if (!table) {
            return table.error();
        }
        const std::vector<u8>& t = table.value();
        const u64 count = le32(&t[4]);
        const u64 entry = le32(&t[8]);
        const u64 start = le32(&t[0x0C]);
        size_ = le64(&t[0x10]);
        const u64 packed = le64(&t[0x18]);
        if (entry != 8 || le64(&t[0x20]) != kLzxFrame || start > t.size() || count > (t.size() - start) / 8) {
            return bad_chm("the LZX reset table is not valid");
        }
        const auto content = system_.find(kContent);
        if (content == system_.end() || content->second.section != 0 || packed > content->second.length) {
            return bad_chm("the compressed content is not there");
        }
        packed_ = content->second;
        packed_.length = packed;
        resets_.resize(static_cast<usize>(count));
        for (u64 k = 0; k < count; ++k) {
            resets_[static_cast<usize>(k)] = le64(&t[static_cast<usize>(start + 8 * k)]);
        }
        frames_ = (size_ + kLzxFrame - 1) / kLzxFrame;
        interval_frames_ = interval / kLzxFrame;
        if (count < std::min<u64>(frames_, 1)) {
            return bad_chm("the LZX reset table is too short");
        }
        decoder_ = std::make_unique<LzxDecoder>(window_bits);
        return {};
    }

    /// Gives the compressed offset of the start of a frame: its reset table entry, or the end after the last frame.
    [[nodiscard]] u64 reset_offset(u64 frame) const noexcept {
        return frame < resets_.size() && frame < frames_ ? resets_[static_cast<usize>(frame)] : packed_.length;
    }

    /// Reads the compressed data of a reset interval and starts the decoder at its first frame.
    Result<void> start_interval(u64 interval, bool keep_window) {
        const u64 first = interval * interval_frames_;
        if (first >= frames_ || first >= resets_.size()) {
            return bad_chm("a reset interval is not in the reset table");
        }
        const u64 from = reset_offset(first);
        const u64 to = reset_offset(std::min(first + interval_frames_, frames_));
        if (from > to || to > packed_.length) {
            return bad_chm("the LZX reset table is not in order");
        }
        input_.resize(static_cast<usize>(to - from));
        if (auto ok = read_plain(packed_, from, input_); !ok) {
            return ok;
        }
        decoder_->reset(input_, first * kLzxFrame, keep_window);
        interval_ = interval;
        done_ = 0;
        out_.resize(static_cast<usize>(interval_frames_ * kLzxFrame));
        return {};
    }

    /// Decodes the next frame of the current interval into out_.
    Result<void> next_frame() {
        const u64 frame = interval_ * interval_frames_ + done_;
        const u64 bytes = std::min<u64>(kLzxFrame, size_ - frame * kLzxFrame);
        auto into = std::span<u8>(out_).subspan(static_cast<usize>(done_ * kLzxFrame), static_cast<usize>(bytes));
        if (auto ok = decoder_->frame(into); !ok) {
            return ok;
        }
        ++done_;
        return {};
    }

    /// Decodes all frames from the start of the section up to a frame, for a match before its reset point.
    Result<void> decode_from_start(u64 frame) {
        const u64 last = frame / interval_frames_;
        for (u64 i = 0; i <= last; ++i) {
            if (auto ok = start_interval(i, i > 0); !ok) {
                return ok;
            }
            const u64 frames = i < last ? std::min(interval_frames_, frames_ - i * interval_frames_)
                                        : frame - i * interval_frames_ + 1;
            while (done_ < frames) {
                if (auto ok = next_frame(); !ok) {
                    return ok;
                }
            }
        }
        return {};
    }

    /// Gives the decoded bytes of a frame: from the current interval, or by decoding from its reset point. A read
    /// after the end of an interval goes on into the next interval with the same window.
    Result<std::span<const u8>> frame_bytes(u64 frame) {
        const u64 interval = frame / interval_frames_;
        const u64 in_interval = frame - interval * interval_frames_;
        if (interval != interval_) {
            const bool next = interval_ != kNone && interval == interval_ + 1 &&
                              done_ == std::min(interval_frames_, frames_ - interval_ * interval_frames_);
            if (auto ok = start_interval(interval, next); !ok) {
                return ok.error();
            }
        }
        while (done_ <= in_interval) {
            if (auto ok = next_frame(); !ok) {
                if (!decoder_->needs_earlier()) {
                    interval_ = kNone;
                    return ok.error();
                }
                if (auto again = decode_from_start(frame); !again) {
                    interval_ = kNone;
                    return again.error();
                }
            }
        }
        const u64 bytes = std::min<u64>(kLzxFrame, size_ - frame * kLzxFrame);
        return std::span<const u8>(out_).subspan(static_cast<usize>(in_interval * kLzxFrame),
                                                 static_cast<usize>(bytes));
    }

    /// Reads bytes of the decoded compressed section from an offset, frame by frame.
    Result<void> read_compressed(u64 at, std::span<u8> out) {
        if (auto ok = load_section(); !ok) {
            return ok;
        }
        if (at > size_ || out.size() > size_ - at) {
            return bad_chm("a file is outside the compressed section");
        }
        usize done = 0;
        while (done < out.size()) {
            const u64 frame = at / kLzxFrame;
            auto bytes = frame_bytes(frame);
            if (!bytes) {
                return bytes.error();
            }
            const usize skip = static_cast<usize>(at - frame * kLzxFrame);
            const usize n = std::min(out.size() - done, bytes.value().size() - skip);
            std::copy_n(bytes.value().begin() + static_cast<std::ptrdiff_t>(skip), n,
                        out.begin() + static_cast<std::ptrdiff_t>(done));
            done += n;
            at += n;
        }
        return {};
    }

    std::unique_ptr<RandomFile> file_;
    ArchiveOptions options_;
    u64 content_{0};                         // The file offset of section 0.
    bool compressed_{false};                 // A file is in the compressed section.
    std::vector<ChmFile> data_;              // By entry.
    std::map<std::string, ChmFile> system_;  // The files whose names start with "::".
    std::unique_ptr<LzxDecoder> decoder_;    // Made at the first read of the compressed section.
    ChmFile packed_;                         // The compressed content, in section 0.
    std::vector<u64> resets_;                // The compressed offset of each frame.
    u64 size_{0};                            // The bytes of the decoded section.
    u64 frames_{0};                          // Its frames.
    u64 interval_frames_{1};                 // The frames of a reset interval.
    std::vector<u8> input_;                  // The compressed data of the current interval.
    std::vector<u8> out_;                    // The decoded frames of the current interval.
    u64 interval_{kNone};                    // The current interval.
    u64 done_{0};                            // Its decoded frames.
};

}  // namespace

/// Checks the signature "ITSF" and the version (2 or 3).
bool sniff_chm(std::span<const u8> head) noexcept {
    return head.size() >= kHeaderV2 && head[0] == 'I' && head[1] == 'T' && head[2] == 'S' && head[3] == 'F' &&
           (le32(&head[4]) == 2 || le32(&head[4]) == 3);
}

/// Opens the file and reads the directory.
Result<std::unique_ptr<Archive>> open_chm(const std::filesystem::path& file, const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    return ChmArchive::open(std::move(opened.value()), options);
}

}  // namespace dc::fs::detail

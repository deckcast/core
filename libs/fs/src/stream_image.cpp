// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The stream compressions: gzip (RFC 1952), bzip2 and ZIP (the ZIP application note). They have no table of blocks,
// so the readers make one: access points of the deflate stream, and the blocks of a bzip2 stream.

#include "codecs.hpp"
#include "packed_internal.hpp"

#include <deckcast/base/thread_pool.hpp>
#include <deckcast/fs/block_source.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <ctime>
#include <future>
#include <optional>
#include <string>
#include <vector>

#if DC_FS_HAVE_ZLIB
#include <zlib.h>
#endif
#if DC_FS_HAVE_BZIP2
#include <bzlib.h>
#endif

namespace dc::fs::detail {

namespace {

/// The bytes of the file that go to a decoder in one read.
constexpr usize kInputBytes = usize{1} << 18U;

/// A stored file of a ZIP archive: the bytes of a range of the file.
class RangeByteSource final : public PackedByteSource {
public:
    /// Keeps the file and the range.
    RangeByteSource(std::unique_ptr<RandomFile> file, u64 offset, u64 size, PackedInfo info)
        : PackedByteSource(size, std::move(info)), file_(std::move(file)), offset_(offset) {}

protected:
    /// Reads from the file.
    Result<void> read_at(u64 offset, std::span<u8> out) override { return file_->read(offset_ + offset, out); }

private:
    std::unique_ptr<RandomFile> file_;
    u64 offset_;
};

#if DC_FS_HAVE_ZLIB

/// Ends an inflate stream that a unique_ptr holds.
struct InflateEnd {
    /// Frees the stream.
    void operator()(z_stream* z) const noexcept {
        inflateEnd(z);
        delete z;
    }
};
using StreamPtr = std::unique_ptr<z_stream, InflateEnd>;

/// A place in a deflate stream where the reader can start: the expanded offset, the offset of the next input byte in
/// the file, and a copy of the decoder (its window and its bits). A point without a copy is the start of a gzip
/// member.
struct AccessPoint {
    u64 out{0};       ///< The offset in the expanded bytes.
    u64 in{0};        ///< The offset of the next input byte in the file.
    StreamPtr state;  ///< The decoder, or nullptr at the start of a member.
};

/// A deflate stream (raw, as in ZIP) or a gzip file of one or more members, read at random through access points
/// every kSpacing bytes.
class InflateSource final : public PackedByteSource {
public:
    /// The expanded bytes between two access points.
    static constexpr u64 kSpacing = u64{8} << 20U;

    /// Keeps the file and the compressed range. gzip selects the gzip wrapper and more than one member.
    InflateSource(std::unique_ptr<RandomFile> file, u64 begin, u64 end, bool gzip, u64 size, PackedInfo info)
        : PackedByteSource(size, std::move(info)), file_(std::move(file)), end_(end), gzip_(gzip) {
        AccessPoint start;
        start.in = begin;
        points_.push_back(std::move(start));
    }

    /// Reads the whole stream one time to find the expanded size and to make all access points. Gives the size.
    Result<u64> scan() {
        std::vector<u8> sink(usize{1} << 20U);
        if (auto r = restart(0); !r.ok()) {
            return r.error();
        }
        while (!finished_) {
            auto n = inflate_some(sink);
            if (!n.ok()) {
                return n.error();
            }
        }
        set_size(out_);
        return out_;
    }

protected:
    /// Goes to the access point before the offset when the live decoder is after it or far before it, skips to the
    /// offset, then expands into out.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        if (!live_ || offset < out_ || offset - out_ > kSpacing) {
            const auto it = std::upper_bound(points_.begin(), points_.end(), offset,
                                             [](u64 v, const AccessPoint& p) { return v < p.out; });
            const usize point = static_cast<usize>(it - points_.begin()) - 1;
            if (!live_ || offset < out_ || points_[point].out > out_) {
                if (auto r = restart(point); !r.ok()) {
                    return r;
                }
            }
        }
        while (out_ < offset) {
            skip_.resize(usize{1} << 18U);
            const u64 n = std::min<u64>(skip_.size(), offset - out_);
            auto got = inflate_some(std::span<u8>(skip_).first(static_cast<usize>(n)));
            if (!got.ok()) {
                return got.error();
            }
            if (got.value() == 0 && finished_) {
                return fail(ErrorCode::parse, name_of(file_->path()) + " ends before its expanded size");
            }
        }
        usize done = 0;
        while (done < out.size()) {
            auto got = inflate_some(out.subspan(done));
            if (!got.ok()) {
                return got.error();
            }
            if (got.value() == 0 && finished_) {
                return fail(ErrorCode::parse, name_of(file_->path()) + " ends before its expanded size");
            }
            done += got.value();
        }
        return {};
    }

private:
    /// Starts the live decoder at an access point: a copy of its state, or a new decoder.
    Result<void> restart(usize point) {
        const AccessPoint& p = points_[point];
        auto* z = new z_stream{};
        int r = Z_OK;
        if (p.state) {
            r = inflateCopy(z, p.state.get());
        } else {
            r = inflateInit2(z, gzip_ ? 15 + 16 : -15);
        }
        if (r != Z_OK) {
            delete z;
            return fail(ErrorCode::internal, "Cannot start zlib");
        }
        live_.reset(z);
        z->next_in = nullptr;
        z->avail_in = 0;
        in_ = p.in;
        out_ = p.out;
        finished_ = false;
        return {};
    }

    /// Fills the input buffer from the file at in_.
    Result<void> fill_input() {
        const u64 n = std::min<u64>(kInputBytes, end_ - in_);
        input_.resize(static_cast<usize>(n));
        if (auto r = file_->read(in_, input_); !r.ok()) {
            return r;
        }
        live_->next_in = input_.data();
        live_->avail_in = static_cast<uInt>(n);
        in_ += n;
        return {};
    }

    /// Gives the file offset of the next input byte that the decoder has not taken.
    [[nodiscard]] u64 input_position() const noexcept { return in_ - live_->avail_in; }

    /// Expands up to out.size() bytes, and stops at the next multiple of kSpacing to keep an access point there.
    /// Gives the bytes written; 0 with finished_ at the end of the data.
    Result<usize> inflate_some(std::span<u8> out) {
        if (finished_) {
            return usize{0};
        }
        const u64 boundary = (out_ / kSpacing + 1) * kSpacing;
        const usize want = static_cast<usize>(std::min<u64>(out.size(), boundary - out_));
        live_->next_out = out.data();
        live_->avail_out = static_cast<uInt>(want);
        while (live_->avail_out > 0) {
            if (live_->avail_in == 0) {
                if (in_ >= end_) {
                    finished_ = true;
                    break;
                }
                if (auto r = fill_input(); !r.ok()) {
                    return r.error();
                }
            }
            const int r = inflate(live_.get(), Z_NO_FLUSH);
            if (r == Z_STREAM_END) {
                if (!gzip_ || !next_member()) {
                    finished_ = true;
                    break;
                }
                continue;
            }
            if (r != Z_OK && r != Z_BUF_ERROR) {
                return fail(ErrorCode::parse, "The deflate data of " + name_of(file_->path()) + " is damaged");
            }
            if (r == Z_BUF_ERROR && live_->avail_in != 0) {
                return fail(ErrorCode::parse, "The deflate data of " + name_of(file_->path()) + " is damaged");
            }
        }
        const usize written = want - live_->avail_out;
        out_ += written;
        if (out_ == boundary && points_.back().out < out_ && !finished_) {
            AccessPoint p;
            p.out = out_;
            p.in = input_position();
            auto* copy = new z_stream{};
            if (inflateCopy(copy, live_.get()) != Z_OK) {
                delete copy;
                return fail(ErrorCode::internal, "Cannot copy the zlib state");
            }
            p.state.reset(copy);
            points_.push_back(std::move(p));
        }
        return written;
    }

    /// After the end of a gzip member: starts the next member when the data after it has a gzip signature. Gives
    /// false at the end of the file or before other bytes.
    bool next_member() {
        const u64 at = input_position();
        std::array<u8, 3> sig{};
        if (end_ - at < 18 || !file_->read(at, sig).ok() || sig[0] != 0x1F || sig[1] != 0x8B || sig[2] != 8) {
            return false;
        }
        inflateReset(live_.get());
        if (points_.back().out < out_) {
            AccessPoint p;
            p.out = out_;
            p.in = at;
            auto* copy = new z_stream{};
            if (inflateCopy(copy, live_.get()) == Z_OK) {
                p.state.reset(copy);
                points_.push_back(std::move(p));
            } else {
                delete copy;
            }
        }
        return true;
    }

    std::unique_ptr<RandomFile> file_;
    u64 end_;
    bool gzip_;
    std::vector<AccessPoint> points_;
    StreamPtr live_;
    u64 in_{0};
    u64 out_{0};
    bool finished_{false};
    std::vector<u8> input_;
    std::vector<u8> skip_;
};

#endif

/// Reads bits from a byte buffer, from the most significant bit of each byte.
class BitWriter {
public:
    /// Adds n bits (up to 32) of a value, high bit first.
    void put(u32 value, u32 n) {
        for (u32 i = n; i > 0; --i) {
            bit((value >> (i - 1)) & 1U);
        }
    }
    /// Adds one bit.
    void bit(u32 b) {
        if (count_ % 8 == 0) {
            bytes_.push_back(0);
        }
        if (b != 0) {
            bytes_.back() = static_cast<u8>(bytes_.back() | (0x80U >> (count_ % 8)));
        }
        ++count_;
    }
    /// Adds bits of a buffer, from bit first to bit end.
    void copy(std::span<const u8> in, u64 first, u64 end) {
        u64 b = first;
        // Bit by bit to the next byte of the output, then a byte at a time.
        while (b < end && count_ % 8 != 0) {
            bit((in[static_cast<usize>(b / 8)] >> (7 - b % 8)) & 1U);
            ++b;
        }
        const u32 shift = static_cast<u32>(b % 8);
        while (end - b >= 8) {
            const usize i = static_cast<usize>(b / 8);
            const u32 v = shift == 0 ? in[i] : ((u32{in[i]} << shift) | (u32{in[i + 1]} >> (8 - shift))) & 0xFFU;
            bytes_.push_back(static_cast<u8>(v));
            count_ += 8;
            b += 8;
        }
        while (b < end) {
            bit((in[static_cast<usize>(b / 8)] >> (7 - b % 8)) & 1U);
            ++b;
        }
    }
    /// Gives the bytes; the last byte has zero bits after the last bit.
    [[nodiscard]] std::vector<u8>& bytes() noexcept { return bytes_; }

private:
    std::vector<u8> bytes_;
    u64 count_{0};
};

/// The 48-bit signature of a bzip2 block (the BCD digits of pi).
constexpr u64 kBzBlockMagic = 0x314159265359ULL;
/// The 48-bit signature of the end of a bzip2 stream (the BCD digits of the square root of pi).
constexpr u64 kBzEndMagic = 0x177245385090ULL;

/// One bzip2 block: its bits in the file, its level, and its expanded bytes.
struct BzBlock {
    u64 bit_start{0};  ///< The first bit of the block signature.
    u64 bit_end{0};    ///< The bit after the block: the next signature.
    u32 crc{0};        ///< The CRC of the block (the 32 bits after its signature).
    char level{'9'};   ///< The level of its stream ('1' to '9').
    u64 out{0};        ///< The offset of its expanded bytes.
    u64 size{0};       ///< The expanded bytes.
};

/// Makes one bzip2 stream of one block: the stream header, the bits of the block, the end signature and the stream
/// CRC (the CRC of the one block).
std::vector<u8> bz_single_stream(std::span<const u8> bits, u64 bit_offset, const BzBlock& b) {
    BitWriter w;
    w.put('B', 8);
    w.put('Z', 8);
    w.put('h', 8);
    w.put(static_cast<u32>(b.level), 8);
    w.copy(bits, b.bit_start - bit_offset, b.bit_end - bit_offset);
    w.put(static_cast<u32>(kBzEndMagic >> 24U), 24);
    w.put(static_cast<u32>(kBzEndMagic & 0xFFFFFFU), 24);
    w.put(b.crc, 32);
    return std::move(w.bytes());
}

/// A bzip2 file of one or more streams, read one block at a time. The last block that was expanded stays in memory.
class BzipSource final : public PackedByteSource {
public:
    /// Keeps the file and the blocks.
    BzipSource(std::unique_ptr<RandomFile> file, std::vector<BzBlock> blocks, u64 size, PackedInfo info)
        : PackedByteSource(size, std::move(info)), file_(std::move(file)), blocks_(std::move(blocks)) {}

    /// Expands a block from the file.
    static Result<std::vector<u8>> expand(RandomFile& file, const BzBlock& b) {
        const u64 first_byte = b.bit_start / 8;
        const u64 last_byte = (b.bit_end + 7) / 8;
        std::vector<u8> raw(static_cast<usize>(last_byte - first_byte));
        if (auto r = file.read(first_byte, raw); !r.ok()) {
            return r.error();
        }
        const auto stream = bz_single_stream(raw, first_byte * 8, b);
        // A block holds at most 900 kB before the first run-length step, which can make it 51 times larger.
        return bunzip2_any(stream, usize{900000} * 52);
    }

protected:
    /// Copies the bytes from each block in the range.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const auto it =
                std::upper_bound(blocks_.begin(), blocks_.end(), at, [](u64 v, const BzBlock& b) { return v < b.out; });
            const usize index = static_cast<usize>(it - blocks_.begin()) - 1;
            const BzBlock& b = blocks_[index];
            if (cached_ != index) {
                auto bytes = expand(*file_, b);
                if (!bytes.ok()) {
                    cached_ = ~usize{0};
                    return bytes.error();
                }
                cache_ = std::move(bytes).value();
                cached_ = index;
            }
            const u64 skip = at - b.out;
            const usize n = static_cast<usize>(std::min<u64>(out.size() - done, cache_.size() - skip));
            if (n == 0) {
                return fail(ErrorCode::parse, "A bzip2 block of " + name_of(file_->path()) + " is short");
            }
            std::memcpy(out.data() + done, cache_.data() + skip, n);
            done += n;
        }
        return {};
    }

private:
    std::unique_ptr<RandomFile> file_;
    std::vector<BzBlock> blocks_;
    std::vector<u8> cache_;
    usize cached_{~usize{0}};
};

/// Finds the blocks of the bzip2 streams in a range of a file by their signatures, then expands each block (on all
/// processors) to learn its size.
Result<std::unique_ptr<PackedByteSource>> open_bzip2_range(std::unique_ptr<RandomFile> file, u64 begin, u64 end,
                                                           PackedInfo info) {
    if (!have_bzip2()) {
        return fail(ErrorCode::unsupported, "This build has no bzip2");
    }
    std::vector<BzBlock> blocks;
    std::vector<u8> buffer(usize{1} << 20U);
    u64 window = 0;
    u64 bytes_in = 0;
    char level = '9';
    u64 header_at = begin;  // The byte where a stream header is expected.
    constexpr u64 kMask = (u64{1} << 48U) - 1;
    const auto close_block = [&](u64 bit) {
        if (!blocks.empty() && blocks.back().bit_end == 0) {
            blocks.back().bit_end = bit;
        }
    };
    for (u64 at = begin; at < end; at += buffer.size()) {
        const u64 n = std::min<u64>(buffer.size(), end - at);
        if (auto r = file->read(at, std::span<u8>(buffer).first(static_cast<usize>(n))); !r.ok()) {
            return r.error();
        }
        for (usize i = 0; i < n; ++i) {
            const u64 pos = at + i;
            if (pos == header_at + 3 && pos >= begin + 3) {
                // The level of the stream header "BZhN" that ends at this byte.
                if (buffer[i] >= '1' && buffer[i] <= '9' && ((window & 0xFFFFFFU) == 0x425A68U)) {
                    level = static_cast<char>(buffer[i]);
                }
            }
            window = (window << 8U) | buffer[i];
            ++bytes_in;
            if (bytes_in < 6) {
                continue;
            }
            for (u32 s = 0; s < 8; ++s) {
                const u64 v = (window >> s) & kMask;
                if (v != kBzBlockMagic && v != kBzEndMagic) {
                    continue;
                }
                const u64 bit = (pos + 1) * 8 - s - 48;
                if (bit < begin * 8 + 32) {
                    continue;
                }
                close_block(bit);
                if (v == kBzBlockMagic) {
                    BzBlock b;
                    b.bit_start = bit;
                    b.level = level;
                    blocks.push_back(b);
                } else {
                    // The stream CRC (32 bits) follows, then the bits up to the next byte; a new stream can start.
                    header_at = (bit + 48 + 32 + 7) / 8;
                }
            }
        }
    }
    if (blocks.empty() || blocks.back().bit_end == 0) {
        return fail(ErrorCode::parse, name_of(file->path()) + " has no complete bzip2 block");
    }
    // The CRC of each block: the 32 bits after its signature.
    for (BzBlock& b : blocks) {
        std::array<u8, 6> c{};
        const u64 byte = (b.bit_start + 48) / 8;
        if (auto r = file->read_padded(byte, c); !r.ok()) {
            return r.error();
        }
        const u64 v = get_be(c.data(), 6);
        const u32 shift = static_cast<u32>(16 - (b.bit_start + 48) % 8);
        b.crc = static_cast<u32>(v >> shift);
    }
    // The sizes: each block is expanded on a worker; each worker opens the file again.
    std::vector<std::future<Result<u64>>> sizes;
    {
        ThreadPool pool;
        const auto path = file->path();
        for (const BzBlock& b : blocks) {
            sizes.push_back(pool.submit([path, b]() -> Result<u64> {
                auto f = RandomFile::open(path);
                if (!f.ok()) {
                    return f.error();
                }
                auto bytes = BzipSource::expand(*f.value(), b);
                if (!bytes.ok()) {
                    return bytes.error();
                }
                return u64{bytes.value().size()};
            }));
        }
        pool.wait_idle();
    }
    u64 out = 0;
    for (usize i = 0; i < blocks.size(); ++i) {
        auto s = sizes[i].get();
        if (!s.ok()) {
            return fail(s.error().code, s.error().message + " in " + name_of(file->path()));
        }
        blocks[i].out = out;
        blocks[i].size = s.value();
        out += s.value();
    }
    info.block_bytes = static_cast<u32>((blocks.front().level - '0') * 100000);
    return std::unique_ptr<PackedByteSource>(
        std::make_unique<BzipSource>(std::move(file), std::move(blocks), out, std::move(info)));
}

/// Gives the DOS date and time of now: the date in the high 16 bits.
u32 dos_now() noexcept {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    const auto year = static_cast<u32>(std::max(tm.tm_year - 80, 0));
    const u32 date = (year << 9U) | (static_cast<u32>(tm.tm_mon + 1) << 5U) | static_cast<u32>(tm.tm_mday);
    const u32 time =
        (static_cast<u32>(tm.tm_hour) << 11U) | (static_cast<u32>(tm.tm_min) << 5U) | (static_cast<u32>(tm.tm_sec) / 2);
    return (date << 16U) | time;
}

/// Compresses the source with a raw deflate stream into the file, and gives the CRC-32 of the source bytes.
Result<u32> deflate_into(OutputFile& out, BlockSource& source, int level, bool gzip_wrap,
                         const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
#if DC_FS_HAVE_ZLIB
    (void)gzip_wrap;
    z_stream z{};
    if (deflateInit2(&z, std::clamp(level, 1, 9), Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return fail(ErrorCode::internal, "Cannot start zlib");
    }
    struct End {
        z_stream* z;
        ~End() { deflateEnd(z); }
    } end{&z};
    const u64 size = source_bytes(source);
    std::vector<u8> in(usize{1} << 20U);
    std::vector<u8> packed(usize{1} << 20U);
    uLong crc = crc32(0, nullptr, 0);
    u64 done = 0;
    while (true) {
        const u64 n = std::min<u64>(in.size(), size - done);
        if (n > 0) {
            if (is_cancelled(cancel)) {
                return cancelled();
            }
            if (auto r = source.read_bytes(done, std::span<u8>(in).first(static_cast<usize>(n))); !r.ok()) {
                return r.error();
            }
            crc = crc32(crc, in.data(), static_cast<uInt>(n));
        }
        done += n;
        const int flush = done == size ? Z_FINISH : Z_NO_FLUSH;
        z.next_in = in.data();
        z.avail_in = static_cast<uInt>(n);
        int r = Z_OK;
        do {
            z.next_out = packed.data();
            z.avail_out = static_cast<uInt>(packed.size());
            r = deflate(&z, flush);
            if (r == Z_STREAM_ERROR) {
                return fail(ErrorCode::internal, "zlib cannot compress the image");
            }
            if (auto w = out.append(std::span<const u8>(packed).first(packed.size() - z.avail_out)); !w.ok()) {
                return w.error();
            }
        } while (z.avail_out == 0);
        report(progress, done, size);
        if (flush == Z_FINISH) {
            break;
        }
    }
    return static_cast<u32>(crc);
#else
    (void)out;
    (void)source;
    (void)level;
    (void)gzip_wrap;
    (void)progress;
    (void)cancel;
    return fail(ErrorCode::unsupported, "This build has no zlib");
#endif
}

/// Gives the expanded size and the facts of the largest file of a ZIP archive.
struct ZipEntry {
    std::string name;  ///< The name in the archive.
    u16 flags{0};      ///< The general purpose flags.
    u16 method{0};     ///< The compression method.
    u64 packed{0};     ///< The compressed bytes.
    u64 size{0};       ///< The expanded bytes.
    u64 local{0};      ///< The offset of the local header.
};

/// Reads the ZIP64 extra field of a central directory entry: the values that are FFFFFFFFh, in order.
void read_zip64_extra(std::span<const u8> extra, ZipEntry& e, bool size_max, bool packed_max, bool local_max) {
    usize i = 0;
    while (i + 4 <= extra.size()) {
        const auto id = static_cast<u16>(get_le(&extra[i], 2));
        const auto len = static_cast<usize>(get_le(&extra[i + 2], 2));
        if (i + 4 + len > extra.size()) {
            return;
        }
        if (id == 1) {
            usize at = i + 4;
            const auto take = [&](bool wanted, u64& v) {
                if (wanted && at + 8 <= i + 4 + len) {
                    v = get_le(&extra[at], 8);
                    at += 8;
                }
            };
            take(size_max, e.size);
            take(packed_max, e.packed);
            take(local_max, e.local);
            return;
        }
        i += 4 + len;
    }
}

/// Tells if a name has an extension of a disc or disk image.
bool image_name(const std::string& name) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    for (const char* ext : {".iso", ".bin", ".img", ".ima", ".udf", ".toast", ".cdr", ".vfd", ".flp", ".dsk"}) {
        const std::string e(ext);
        if (lower.size() > e.size() && lower.compare(lower.size() - e.size(), e.size(), e) == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

/// Reads the gzip members once to find the size.
Result<std::unique_ptr<PackedByteSource>> open_gzip(std::unique_ptr<RandomFile> file) {
#if DC_FS_HAVE_ZLIB
    PackedInfo info;
    info.format = PackedFormat::gzip;
    // The name of the first member (FNAME), when it has one.
    std::array<u8, 10> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    if ((h[3] & 0x08U) != 0) {
        u64 at = 10;
        if ((h[3] & 0x04U) != 0) {
            std::array<u8, 2> x{};
            if (file->read(at, x).ok()) {
                at += 2 + get_le(x.data(), 2);
            }
        }
        std::string name;
        std::array<u8, 1> c{};
        while (name.size() < 1024 && file->read(at++, c).ok() && c[0] != 0) {
            name += static_cast<char>(c[0]);
        }
        info.inner_name = std::filesystem::path(name).filename();
    }
    const u64 end = file->size();
    auto source = std::make_unique<InflateSource>(std::move(file), 0, end, true, 0, info);
    auto size = source->scan();
    if (!size.ok()) {
        return size.error();
    }
    return std::unique_ptr<PackedByteSource>(std::move(source));
#else
    (void)file;
    return fail(ErrorCode::unsupported, "This build has no zlib");
#endif
}

/// The blocks of the streams of the whole file.
Result<std::unique_ptr<PackedByteSource>> open_bzip2(std::unique_ptr<RandomFile> file) {
    PackedInfo info;
    info.format = PackedFormat::bzip2;
    const u64 end = file->size();
    return open_bzip2_range(std::move(file), 0, end, std::move(info));
}

/// The end of central directory record (and the ZIP64 one), the central directory, then the local header of the
/// largest file with an image extension (else the largest file).
Result<std::unique_ptr<PackedByteSource>> open_zip(std::unique_ptr<RandomFile> file) {
    const std::string name = name_of(file->path());
    const u64 size = file->size();
    const u64 tail = std::min<u64>(size, 65536 + 22);
    std::vector<u8> t(static_cast<usize>(tail));
    if (auto r = file->read(size - tail, t); !r.ok()) {
        return r.error();
    }
    usize eocd = t.size();
    for (usize i = t.size() >= 22 ? t.size() - 22 + 1 : 0; i > 0; --i) {
        if (get_le(&t[i - 1], 4) == 0x06054B50U) {
            eocd = i - 1;
            break;
        }
    }
    if (eocd == t.size()) {
        return fail(ErrorCode::parse, name + " has no ZIP end record");
    }
    u64 entries = get_le(&t[eocd + 10], 2);
    u64 cd_size = get_le(&t[eocd + 12], 4);
    u64 cd_offset = get_le(&t[eocd + 16], 4);
    if (eocd >= 20 && get_le(&t[eocd - 20], 4) == 0x07064B50U) {
        const u64 z64 = get_le(&t[eocd - 20 + 8], 8);
        std::array<u8, 56> r64{};
        if (auto r = file->read(z64, r64); !r.ok() || get_le(r64.data(), 4) != 0x06064B50U) {
            return fail(ErrorCode::parse, name + " has a damaged ZIP64 end record");
        }
        entries = get_le(&r64[32], 8);
        cd_size = get_le(&r64[40], 8);
        cd_offset = get_le(&r64[48], 8);
    }
    if (cd_offset + cd_size > size || cd_size > (u64{256} << 20U)) {
        return fail(ErrorCode::parse, name + " has a damaged ZIP central directory");
    }
    std::vector<u8> cd(static_cast<usize>(cd_size));
    if (auto r = file->read(cd_offset, cd); !r.ok()) {
        return r.error();
    }
    std::optional<ZipEntry> best;
    usize at = 0;
    for (u64 n = 0; n < entries && at + 46 <= cd.size(); ++n) {
        if (get_le(&cd[at], 4) != 0x02014B50U) {
            return fail(ErrorCode::parse, name + " has a damaged ZIP central directory");
        }
        ZipEntry e;
        e.flags = static_cast<u16>(get_le(&cd[at + 8], 2));
        e.method = static_cast<u16>(get_le(&cd[at + 10], 2));
        e.packed = get_le(&cd[at + 20], 4);
        e.size = get_le(&cd[at + 24], 4);
        const auto name_len = static_cast<usize>(get_le(&cd[at + 28], 2));
        const auto extra_len = static_cast<usize>(get_le(&cd[at + 30], 2));
        const auto comment_len = static_cast<usize>(get_le(&cd[at + 32], 2));
        e.local = get_le(&cd[at + 42], 4);
        if (at + 46 + name_len + extra_len > cd.size()) {
            break;
        }
        e.name.assign(reinterpret_cast<const char*>(&cd[at + 46]), name_len);
        read_zip64_extra(std::span<const u8>(cd).subspan(at + 46 + name_len, extra_len), e, e.size == 0xFFFFFFFFU,
                         e.packed == 0xFFFFFFFFU, e.local == 0xFFFFFFFFU);
        at += 46 + name_len + extra_len + comment_len;
        if (!e.name.empty() && e.name.back() == '/') {
            continue;  // A folder.
        }
        const bool better = !best || (image_name(e.name) && !image_name(best->name)) ||
                            (image_name(e.name) == image_name(best->name) && e.size > best->size);
        if (better) {
            best = e;
        }
    }
    if (!best) {
        return fail(ErrorCode::parse, name + " has no file");
    }
    const ZipEntry& e = *best;
    if ((e.flags & 0x0001U) != 0) {
        return fail(ErrorCode::unsupported, name + " has an encrypted file");
    }
    std::array<u8, 30> local{};
    if (auto r = file->read(e.local, local); !r.ok() || get_le(local.data(), 4) != 0x04034B50U) {
        return fail(ErrorCode::parse, name + " has a damaged ZIP local header");
    }
    const u64 data = e.local + 30 + get_le(&local[26], 2) + get_le(&local[28], 2);
    if (data > size || e.packed > size - data) {
        return fail(ErrorCode::parse, name + " has a file outside the archive");
    }
    PackedInfo info;
    info.format = PackedFormat::zip;
    info.inner_name = std::filesystem::path(e.name);
    switch (e.method) {
        case 0:
            return std::unique_ptr<PackedByteSource>(
                std::make_unique<RangeByteSource>(std::move(file), data, e.size, std::move(info)));
        case 8:
#if DC_FS_HAVE_ZLIB
            return std::unique_ptr<PackedByteSource>(
                std::make_unique<InflateSource>(std::move(file), data, data + e.packed, false, e.size, info));
#else
            return fail(ErrorCode::unsupported, "This build has no zlib");
#endif
        case 12: return open_bzip2_range(std::move(file), data, data + e.packed, std::move(info));
        default:
            return fail(ErrorCode::unsupported,
                        name + " uses ZIP compression method " + std::to_string(e.method) + ", which Dub cannot read");
    }
}

/// A gzip header with the name (FNAME), the raw deflate stream, then the CRC-32 and the size (modulo 2^32).
Result<void> write_gzip(OutputFile& out, BlockSource& source, const PackOptions& options,
                        const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    std::vector<u8> head{0x1F, 0x8B, 8, 0x08, 0, 0, 0, 0, static_cast<u8>(options.level >= 9 ? 2 : 0), 255};
    const auto t = static_cast<u64>(std::time(nullptr));
    put_le(&head[4], t & 0xFFFFFFFFU, 4);
    const std::string inner = options.inner_name.filename().string();
    head.insert(head.end(), inner.begin(), inner.end());
    head.push_back(0);
    if (auto r = out.append(head); !r.ok()) {
        return r;
    }
    auto crc = deflate_into(out, source, options.level, true, progress, cancel);
    if (!crc.ok()) {
        return crc.error();
    }
    std::array<u8, 8> trailer{};
    put_le(&trailer[0], crc.value(), 4);
    put_le(&trailer[4], source_bytes(source) & 0xFFFFFFFFU, 4);
    return out.append(trailer);
}

/// The stream interface of libbzip2, 1 MiB at a time.
Result<void> write_bzip2(OutputFile& out, BlockSource& source, const PackOptions& options,
                         const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
#if DC_FS_HAVE_BZIP2
    bz_stream z{};
    if (BZ2_bzCompressInit(&z, std::clamp(options.level, 1, 9), 0, 0) != BZ_OK) {
        return fail(ErrorCode::internal, "Cannot start bzip2");
    }
    struct End {
        bz_stream* z;
        ~End() { BZ2_bzCompressEnd(z); }
    } end{&z};
    const u64 size = source_bytes(source);
    std::vector<u8> in(usize{1} << 20U);
    std::vector<u8> packed(usize{1} << 20U);
    u64 done = 0;
    while (true) {
        const u64 n = std::min<u64>(in.size(), size - done);
        if (n > 0) {
            if (is_cancelled(cancel)) {
                return cancelled();
            }
            if (auto r = source.read_bytes(done, std::span<u8>(in).first(static_cast<usize>(n))); !r.ok()) {
                return r;
            }
        }
        done += n;
        const int action = done == size ? BZ_FINISH : BZ_RUN;
        z.next_in = reinterpret_cast<char*>(in.data());
        z.avail_in = static_cast<unsigned int>(n);
        int r = BZ_RUN_OK;
        do {
            z.next_out = reinterpret_cast<char*>(packed.data());
            z.avail_out = static_cast<unsigned int>(packed.size());
            r = BZ2_bzCompress(&z, action);
            if (r < 0) {
                return fail(ErrorCode::internal, "bzip2 cannot compress the image");
            }
            if (auto w = out.append(std::span<const u8>(packed).first(packed.size() - z.avail_out)); !w.ok()) {
                return w;
            }
        } while (action == BZ_FINISH ? r != BZ_STREAM_END : z.avail_in > 0);
        report(progress, done, size);
        if (action == BZ_FINISH) {
            return {};
        }
    }
#else
    (void)out;
    (void)source;
    (void)options;
    (void)progress;
    (void)cancel;
    return fail(ErrorCode::unsupported, "This build has no bzip2");
#endif
}

/// The local header (with a ZIP64 extra field for a large image), the deflate data, the central directory and the
/// end records. The CRC and the sizes go into the local header after the data.
Result<void> write_zip(OutputFile& out, BlockSource& source, const PackOptions& options,
                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const std::string inner = options.inner_name.filename().string();
    const u64 size = source_bytes(source);
    const bool z64 = size >= 0xFFFF0000ULL;
    const u32 when = dos_now();
    const u16 needed = z64 ? 45 : 20;
    std::vector<u8> local(30);
    put_le(&local[0], 0x04034B50U, 4);
    put_le(&local[4], needed, 2);
    put_le(&local[6], 0x0800, 2);  // The name is UTF-8.
    put_le(&local[8], 8, 2);
    put_le(&local[10], when & 0xFFFFU, 2);
    put_le(&local[12], when >> 16U, 2);
    put_le(&local[26], inner.size(), 2);
    put_le(&local[28], z64 ? 20 : 0, 2);
    local.insert(local.end(), inner.begin(), inner.end());
    if (z64) {
        std::array<u8, 20> extra{};
        put_le(&extra[0], 1, 2);
        put_le(&extra[2], 16, 2);
        local.insert(local.end(), extra.begin(), extra.end());
    }
    if (auto r = out.append(local); !r.ok()) {
        return r;
    }
    const u64 data = out.size();
    auto crc = deflate_into(out, source, options.level, false, progress, cancel);
    if (!crc.ok()) {
        return crc.error();
    }
    const u64 packed = out.size() - data;
    if (!z64 && packed >= 0xFFFFFFFFULL) {
        return fail(ErrorCode::internal, "The ZIP data is too large without ZIP64");
    }
    // The CRC and the sizes in the local header.
    put_le(&local[14], crc.value(), 4);
    put_le(&local[18], z64 ? 0xFFFFFFFFU : packed, 4);
    put_le(&local[22], z64 ? 0xFFFFFFFFU : size, 4);
    if (z64) {
        put_le(&local[30 + inner.size() + 4], size, 8);
        put_le(&local[30 + inner.size() + 12], packed, 8);
    }
    if (auto r = out.write_at(0, local); !r.ok()) {
        return r;
    }
    const u64 cd_offset = out.size();
    std::vector<u8> cd(46);
    put_le(&cd[0], 0x02014B50U, 4);
    put_le(&cd[4], needed, 2);
    put_le(&cd[6], needed, 2);
    put_le(&cd[8], 0x0800, 2);
    put_le(&cd[10], 8, 2);
    put_le(&cd[12], when & 0xFFFFU, 2);
    put_le(&cd[14], when >> 16U, 2);
    put_le(&cd[16], crc.value(), 4);
    put_le(&cd[20], z64 ? 0xFFFFFFFFU : packed, 4);
    put_le(&cd[24], z64 ? 0xFFFFFFFFU : size, 4);
    put_le(&cd[28], inner.size(), 2);
    put_le(&cd[30], z64 ? 20 : 0, 2);
    cd.insert(cd.end(), inner.begin(), inner.end());
    if (z64) {
        std::array<u8, 20> extra{};
        put_le(&extra[0], 1, 2);
        put_le(&extra[2], 16, 2);
        put_le(&extra[4], size, 8);
        put_le(&extra[12], packed, 8);
        cd.insert(cd.end(), extra.begin(), extra.end());
    }
    const u64 cd_size = cd.size();
    if (z64) {
        std::array<u8, 56> r64{};
        put_le(&r64[0], 0x06064B50U, 4);
        put_le(&r64[4], 44, 8);
        put_le(&r64[12], needed, 2);
        put_le(&r64[14], needed, 2);
        put_le(&r64[24], 1, 8);
        put_le(&r64[32], 1, 8);
        put_le(&r64[40], cd_size, 8);
        put_le(&r64[48], cd_offset, 8);
        const u64 r64_offset = cd_offset + cd_size;
        cd.insert(cd.end(), r64.begin(), r64.end());
        std::array<u8, 20> locator{};
        put_le(&locator[0], 0x07064B50U, 4);
        put_le(&locator[8], r64_offset, 8);
        put_le(&locator[16], 1, 4);
        cd.insert(cd.end(), locator.begin(), locator.end());
    }
    std::array<u8, 22> eocd{};
    put_le(&eocd[0], 0x06054B50U, 4);
    put_le(&eocd[8], 1, 2);
    put_le(&eocd[10], 1, 2);
    put_le(&eocd[12], cd_size, 4);
    put_le(&eocd[16], std::min<u64>(cd_offset, 0xFFFFFFFFU), 4);
    cd.insert(cd.end(), eocd.begin(), eocd.end());
    return out.append(cd);
}

}  // namespace dc::fs::detail

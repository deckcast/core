// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "chd.hpp"
#include "codecs.hpp"
#include "le_bytes.hpp"
#include "packed_internal.hpp"
#include "text_codec.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/packed_image.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {

using detail::ascii_upper;
using detail::get_le;
using detail::put_le;

namespace detail {

namespace {

/// A compressed image of blocks of one size, each stored alone (CSO, ZSO, DAX, JSO, ISZ and the
/// formats of game discs). The last block that
/// was expanded stays in memory.
class TableSource final : public PackedByteSource {
public:
    /// Keeps the files, the parts of the data in them, and the blocks.
    TableSource(std::vector<std::unique_ptr<RandomFile>> files, std::vector<DataPart> parts,
                std::vector<TableBlock> blocks, u32 block_bytes, u64 size, PackedInfo info)
        : PackedByteSource(size, std::move(info)),
          files_(std::move(files)),
          parts_(std::move(parts)),
          blocks_(std::move(blocks)),
          block_bytes_(block_bytes),
          cache_(block_bytes) {
        mutable_info().block_bytes = block_bytes;
    }

protected:
    /// Copies the bytes from each block in the range.
    Result<void> read_at(u64 offset, std::span<u8> out) override {
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 index = at / block_bytes_;
            const u64 skip = at % block_bytes_;
            const usize n = static_cast<usize>(std::min<u64>(out.size() - done, block_bytes_ - skip));
            if (index >= blocks_.size()) {
                return fail(ErrorCode::parse, "The block table of " + name_of(files_.front()->path()) + " is short");
            }
            const TableBlock& block = blocks_[static_cast<usize>(index)];
            if (block.kind == BlockKind::zero) {
                std::memset(out.data() + done, 0, n);
            } else if (block.kind == BlockKind::plain) {
                if (auto r = read_data(block.offset + skip, out.subspan(done, n)); !r.ok()) {
                    return r;
                }
            } else {
                if (cached_ != index) {
                    if (auto r = expand(block); !r.ok()) {
                        cached_ = ~u64{0};
                        return r;
                    }
                    cached_ = index;
                }
                std::memcpy(out.data() + done, cache_.data() + skip, n);
            }
            done += n;
        }
        return {};
    }

private:
    /// Reads bytes of the data from the files that hold them.
    Result<void> read_data(u64 offset, std::span<u8> out) {
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const auto it = std::upper_bound(parts_.begin(), parts_.end(), at,
                                             [](u64 v, const DataPart& p) { return v < p.start; });
            if (it == parts_.begin() || at >= (it - 1)->start + (it - 1)->length) {
                return fail(ErrorCode::parse, name_of(files_.front()->path()) + " ends before its data");
            }
            const DataPart& part = *(it - 1);
            const usize n = static_cast<usize>(std::min<u64>(out.size() - done, part.start + part.length - at));
            if (auto r = files_[part.file]->read(part.offset + (at - part.start), out.subspan(done, n)); !r.ok()) {
                return r;
            }
            done += n;
        }
        return {};
    }

    /// Reads a stored block and expands it into the cache. A block that gives fewer bytes gets zeros after them.
    Result<void> expand(const TableBlock& block) {
        packed_.resize(block.stored);
        if (auto r = read_data(block.offset, packed_); !r.ok()) {
            return r;
        }
        Result<usize> n = usize{0};
        switch (block.kind) {
            case BlockKind::deflate: n = inflate_block(packed_, cache_, DeflateWrap::raw); break;
            case BlockKind::zlib: n = inflate_block(packed_, cache_, DeflateWrap::any); break;
            case BlockKind::lz4: n = lz4_decompress(packed_, cache_); break;
            case BlockKind::lzo: n = lzo1x_decompress(packed_, cache_); break;
            case BlockKind::bzip2: {
                // UltraISO can write a bzip2 chunk without its "BZh" signature; put it back.
                if (packed_.size() >= 4 && std::memcmp(packed_.data(), "BZh", 3) != 0) {
                    std::memcpy(packed_.data(), "BZh", 3);
                }
                n = bunzip2_block(packed_, cache_);
                break;
            }
            case BlockKind::zero:
            case BlockKind::plain: break;
        }
        if (!n.ok()) {
            return fail(n.error().code, n.error().message + " in " + name_of(files_.front()->path()) + " at byte " +
                                            std::to_string(block.offset));
        }
        std::fill(cache_.begin() + static_cast<std::ptrdiff_t>(n.value()), cache_.end(), u8{0});
        return {};
    }

    std::vector<std::unique_ptr<RandomFile>> files_;
    std::vector<DataPart> parts_;
    std::vector<TableBlock> blocks_;
    u32 block_bytes_;
    std::vector<u8> cache_;
    std::vector<u8> packed_;
    u64 cached_{~u64{0}};
};

}  // namespace

/// The blocks of a table are in a TableSource.
std::unique_ptr<PackedByteSource> make_table_source(std::vector<std::unique_ptr<RandomFile>> files,
                                                    std::vector<DataPart> parts, std::vector<TableBlock> blocks,
                                                    u32 block_bytes, u64 size, PackedFormat format) {
    PackedInfo info;
    info.format = format;
    return std::make_unique<TableSource>(std::move(files), std::move(parts), std::move(blocks), block_bytes, size,
                                         std::move(info));
}

/// The whole file is one part.
Result<std::unique_ptr<PackedByteSource>> table_of_one_file(std::unique_ptr<RandomFile> file,
                                                            std::vector<TableBlock> blocks, u32 block_bytes, u64 size,
                                                            PackedFormat format) {
    const u64 file_size = file->size();
    for (const TableBlock& b : blocks) {
        if (b.kind != BlockKind::zero && (b.offset > file_size || b.stored > file_size - b.offset)) {
            return fail(ErrorCode::parse, name_of(file->path()) + " has a block outside the file");
        }
    }
    std::vector<std::unique_ptr<RandomFile>> files;
    files.push_back(std::move(file));
    std::vector<DataPart> parts{{0, file_size, 0, 0}};
    return make_table_source(std::move(files), std::move(parts), std::move(blocks), block_bytes, size, format);
}

namespace {

/// Reads the index of 32-bit entries after a header of CSO, ZSO and JSO: blocks + 1 entries.
Result<std::vector<u32>> read_index(RandomFile& file, u64 at, u64 blocks) {
    if (blocks > (u64{1} << 31U) || at + (blocks + 1) * 4 > file.size()) {
        return fail(ErrorCode::parse, name_of(file.path()) + " has an index outside the file");
    }
    std::vector<u8> raw(static_cast<usize>((blocks + 1) * 4));
    if (auto r = file.read(at, raw); !r.ok()) {
        return r.error();
    }
    std::vector<u32> index(static_cast<usize>(blocks + 1));
    for (usize i = 0; i < index.size(); ++i) {
        index[i] = static_cast<u32>(get_le(&raw[i * 4], 4));
    }
    return index;
}

/// CSO and ZSO: a 24-byte header, then the index. The high bit of an entry marks a plain block (CSO 1 and ZSO) or
/// an LZ4 block (CSO 2); the other bits, shifted by index_shift, give the offset.
Result<std::unique_ptr<PackedByteSource>> open_cso(std::unique_ptr<RandomFile> file, PackedFormat format) {
    std::array<u8, 24> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u64 size = get_le(&h[8], 8);
    const auto block_bytes = static_cast<u32>(get_le(&h[16], 4));
    const u8 version = h[20];
    const u8 shift = h[21];
    if (block_bytes < 512 || block_bytes > (u32{1} << 24U) || (block_bytes & (block_bytes - 1)) != 0 || shift > 31) {
        return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged header");
    }
    const u64 count = (size + block_bytes - 1) / block_bytes;
    auto index = read_index(*file, 24, count);
    if (!index.ok()) {
        return index.error();
    }
    const auto& idx = index.value();
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    for (usize i = 0; i < blocks.size(); ++i) {
        const u64 start = u64{idx[i] & 0x7FFFFFFFU} << shift;
        const u64 end = u64{idx[i + 1] & 0x7FFFFFFFU} << shift;
        if (end < start) {
            return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged index");
        }
        const bool high = (idx[i] & 0x80000000U) != 0;
        const u64 length = end - start;
        TableBlock& b = blocks[i];
        b.offset = start;
        b.stored = static_cast<u32>(std::min<u64>(length, u64{block_bytes} * 2));
        if (format == PackedFormat::zso) {
            b.kind = high ? BlockKind::plain : BlockKind::lz4;
        } else if (version >= 2) {
            b.kind = length >= block_bytes ? BlockKind::plain : (high ? BlockKind::lz4 : BlockKind::deflate);
        } else {
            b.kind = high ? BlockKind::plain : BlockKind::deflate;
        }
        if (b.kind == BlockKind::plain) {
            b.stored = static_cast<u32>(std::min<u64>(length, block_bytes));
        }
    }
    return table_of_one_file(std::move(file), std::move(blocks), block_bytes, size, format);
}

/// DAX: a 32-byte header, the frame offsets, the frame sizes (16 bits) and, from version 1, the areas of plain frames.
/// Version 2 (an extension for images of 4 GiB and more) has the high 32 bits of the size at byte 16 and 64-bit
/// frame offsets.
Result<std::unique_ptr<PackedByteSource>> open_dax(std::unique_ptr<RandomFile> file) {
    constexpr u32 kFrame = 8192;
    std::array<u8, 32> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const u32 version = static_cast<u32>(get_le(&h[8], 4));
    const u32 areas = static_cast<u32>(get_le(&h[12], 4));
    u64 size = get_le(&h[4], 4);
    const bool wide = version >= 2;
    if (wide) {
        size |= get_le(&h[16], 4) << 32U;
    }
    const u64 count = (size + kFrame - 1) / kFrame;
    const u64 offset_bytes = wide ? 8 : 4;
    const u64 table = count * (offset_bytes + 2) + (version >= 1 ? u64{areas} * 8 : 0);
    if (count > (u64{1} << 31U) || areas > count + 1 || 32 + table > file->size()) {
        return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged DAX header");
    }
    std::vector<u8> raw(static_cast<usize>(table));
    if (auto r = file->read(32, raw); !r.ok()) {
        return r.error();
    }
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    const u8* sizes = raw.data() + count * offset_bytes;
    for (usize i = 0; i < blocks.size(); ++i) {
        blocks[i].offset = get_le(raw.data() + i * offset_bytes, static_cast<usize>(offset_bytes));
        blocks[i].stored = static_cast<u32>(get_le(sizes + i * 2, 2));
        blocks[i].kind = BlockKind::zlib;
    }
    if (version >= 1) {
        const u8* nc = sizes + count * 2;
        for (u32 a = 0; a < areas; ++a) {
            const u64 first = get_le(nc + a * 8, 4);
            const u64 n = get_le(nc + a * 8 + 4, 4);
            for (u64 f = first; f < first + n && f < count; ++f) {
                blocks[static_cast<usize>(f)].kind = BlockKind::plain;
                blocks[static_cast<usize>(f)].stored = kFrame;
            }
        }
    }
    return table_of_one_file(std::move(file), std::move(blocks), kFrame, size, PackedFormat::dax);
}

/// JSO: a 48-byte header (block size at byte 6, block headers at 8, method at 10, size at 12, header size at 32),
/// then the index of offsets without flags. A block of the full size is plain.
Result<std::unique_ptr<PackedByteSource>> open_jso(std::unique_ptr<RandomFile> file) {
    std::array<u8, 48> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const auto block_bytes = static_cast<u32>(get_le(&h[6], 2));
    const bool block_headers = h[8] != 0;
    const u8 method = h[10];
    const u64 size = get_le(&h[12], 4);
    u64 header = get_le(&h[32], 4);
    if (header < 48 || header > 4096) {
        header = 48;
    }
    if (block_bytes < 512 || (block_bytes & (block_bytes - 1)) != 0 || method > 1) {
        return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged JSO header");
    }
    const u64 count = (size + block_bytes - 1) / block_bytes;
    auto index = read_index(*file, header, count);
    if (!index.ok()) {
        return index.error();
    }
    const auto& idx = index.value();
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    const u32 skip = block_headers ? 4 : 0;
    for (usize i = 0; i < blocks.size(); ++i) {
        if (idx[i + 1] < idx[i] || idx[i + 1] - idx[i] < skip) {
            return fail(ErrorCode::parse, name_of(file->path()) + " has a damaged index");
        }
        const u32 length = idx[i + 1] - idx[i] - skip;
        blocks[i].offset = u64{idx[i]} + skip;
        blocks[i].stored = std::min(length, block_bytes * 2);
        blocks[i].kind = length >= block_bytes ? BlockKind::plain : (method == 0 ? BlockKind::lzo : BlockKind::zlib);
    }
    return table_of_one_file(std::move(file), std::move(blocks), block_bytes, size, PackedFormat::jso);
}

/// Gives the name of segment n (from 0) of an ISZ image: the .isz file, then .i01, .i02, ...
std::filesystem::path isz_segment(const std::filesystem::path& first, u32 n) {
    if (n == 0) {
        return first;
    }
    auto p = first;
    std::string ext = ".i";
    ext += static_cast<char>('0' + (n / 10) % 10);
    ext += static_cast<char>('0' + n % 10);
    p.replace_extension(ext);
    if (!std::filesystem::exists(p)) {
        for (char& c : ext) {
            c = ascii_upper(c);
        }
        p.replace_extension(ext);
    }
    return p;
}

/// ISZ: a 48-byte header (all values little-endian and packed), an optional segment table, a chunk table and the
/// chunks. Each entry of the chunk table has ptr_len bytes, XOR-coded with the bytes of NOT "IsZ!"; its top two bits
/// give the chunk type (zero, data, zlib, bzip2) and the other bits the stored length.
Result<std::unique_ptr<PackedByteSource>> open_isz(std::unique_ptr<RandomFile> file) {
    std::array<u8, 48> h{};
    if (auto r = file->read(0, h); !r.ok()) {
        return r.error();
    }
    const auto sect_size = static_cast<u32>(get_le(&h[10], 2));
    const u64 total_sectors = get_le(&h[12], 4);
    const u8 password = h[16];
    const u64 nblocks = get_le(&h[25], 4);
    const auto block_bytes = static_cast<u32>(get_le(&h[29], 4));
    const u8 ptr_len = h[33];
    const u64 ptr_offs = get_le(&h[35], 4);
    const u64 seg_offs = get_le(&h[39], 4);
    const u64 data_offs = get_le(&h[43], 4);
    const std::string name = name_of(file->path());
    if (password != 0) {
        return fail(ErrorCode::unsupported, name + " is an ISZ image with a password");
    }
    if (sect_size == 0 || block_bytes == 0 || block_bytes % sect_size != 0 || block_bytes > (u32{1} << 26U) ||
        ptr_len < 2 || ptr_len > 8 || nblocks > (u64{1} << 31U)) {
        return fail(ErrorCode::parse, name + " has a damaged ISZ header");
    }
    const u64 size = total_sectors * sect_size;
    const u64 count = std::max<u64>(nblocks, (size + block_bytes - 1) / block_bytes);
    std::vector<TableBlock> blocks(static_cast<usize>(count));
    if (ptr_offs != 0) {
        if (ptr_offs + nblocks * ptr_len > file->size()) {
            return fail(ErrorCode::parse, name + " has a chunk table outside the file");
        }
        std::vector<u8> raw(static_cast<usize>(nblocks * ptr_len));
        if (auto r = file->read(ptr_offs, raw); !r.ok()) {
            return r.error();
        }
        static constexpr std::array<u8, 4> kCode{0xB6, 0x8C, 0xA5, 0xDE};  // NOT "IsZ!".
        for (usize i = 0; i < raw.size(); ++i) {
            raw[i] ^= kCode[i % 4];
        }
        const u32 bits = ptr_len * 8U - 2U;
        u64 at = 0;
        for (usize i = 0; i < nblocks; ++i) {
            const u64 v = get_le(&raw[i * ptr_len], ptr_len);
            const auto flag = static_cast<u32>(v >> bits);
            const u64 length = v & ((u64{1} << bits) - 1);
            TableBlock& b = blocks[i];
            b.offset = at;
            b.stored = static_cast<u32>(std::min<u64>(length, u64{block_bytes} * 2));
            switch (flag) {
                case 0: b.kind = BlockKind::zero; break;
                case 1: b.kind = BlockKind::plain; break;
                case 2: b.kind = BlockKind::zlib; break;
                default: b.kind = BlockKind::bzip2; break;
            }
            at += length;  // A zero chunk with a length keeps its bytes in the data, as the table says.
        }
    } else {
        for (usize i = 0; i < blocks.size(); ++i) {
            blocks[i] = {u64{i} * block_bytes, block_bytes, BlockKind::plain};
        }
    }
    // The segments: one file, or the files of the segment table (size, chunks, first chunk, data offset, bytes of a
    // chunk that goes on in the next file; 24 bytes each, and an entry of size 0 at the end).
    std::vector<std::unique_ptr<RandomFile>> files;
    std::vector<DataPart> parts;
    const std::filesystem::path first_path = file->path();
    if (seg_offs == 0) {
        parts.push_back({0, file->size() - std::min(data_offs, file->size()), 0, data_offs});
        files.push_back(std::move(file));
    } else {
        std::vector<u8> table(24 * 100);
        const u64 have = std::min<u64>(table.size(), file->size() > seg_offs ? file->size() - seg_offs : 0);
        if (auto r = file->read(seg_offs, std::span<u8>(table).first(static_cast<usize>(have))); !r.ok()) {
            return r.error();
        }
        files.push_back(std::move(file));
        u64 start = 0;
        for (u32 s = 0; s < 99 && (s + 1) * 24 <= have; ++s) {
            const u8* e = &table[s * 24];
            const u64 seg_size = get_le(e, 8);
            if (seg_size == 0) {
                break;
            }
            const u64 chunk_offset = get_le(e + 16, 4);
            if (s > 0) {
                auto opened = RandomFile::open(isz_segment(first_path, s));
                if (!opened.ok()) {
                    return fail(ErrorCode::not_found,
                                "Cannot open segment " + std::to_string(s + 1) + " of " + name_of(first_path));
                }
                files.push_back(std::move(opened).value());
            }
            RandomFile& f = *files.back();
            // The data of segment 0 starts at data_offs. A later segment starts with the rest of a chunk of the
            // segment before it, then has its first chunk at its chunk offset.
            const u64 begin = s == 0 ? data_offs
                                     : (chunk_offset >= get_le(e - 24 + 20, 4) ? chunk_offset - get_le(e - 24 + 20, 4)
                                                                               : chunk_offset);
            const u64 length = f.size() > begin ? f.size() - begin : 0;
            parts.push_back({start, length, files.size() - 1, begin});
            start += length;
        }
    }
    return make_table_source(std::move(files), std::move(parts), std::move(blocks), block_bytes, size,
                             PackedFormat::isz);
}

/// Gives the index shift that keeps the offsets of a table file below 2^31.
u8 index_shift_for(u64 bytes) noexcept {
    u8 shift = 0;
    while (shift < 31 && (bytes >> shift) >= 0x7FFFFFFFULL) {
        ++shift;
    }
    return shift;
}

/// Writes a CSO, ZSO or DAX file: the header and an empty index, the blocks, then the index.
Result<void> write_table(OutputFile& out, BlockSource& source, const PackOptions& options,
                         const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const bool dax = options.format == PackedFormat::dax;
    const u32 block_bytes = dax ? 8192 : options.block_bytes;
    if (block_bytes < 2048 || block_bytes > (u32{1} << 20U) || (block_bytes & (block_bytes - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The block size must be a power of 2 from 2048 to 1 MiB");
    }
    if (options.format != PackedFormat::zso && !have_zlib()) {
        return fail(ErrorCode::unsupported, "This build has no zlib");
    }
    const u64 size = source_bytes(source);
    const u64 count = (size + block_bytes - 1) / block_bytes;
    const bool wide = dax && size >= (u64{1} << 32U);
    // The offsets of CSO and ZSO are 31 bits: with a shift, each block starts at a multiple of 2^shift. The data can
    // be up to the size of the image and the stored blocks a little larger.
    const u8 shift = dax ? 0 : index_shift_for(24 + (count + 1) * 4 + size + count * 64);
    const u64 header = dax ? 32 : 24;
    const u64 table = dax ? count * ((wide ? 8 : 4) + 2) : (count + 1) * 4;
    if (auto r = out.extend(header + table); !r.ok()) {
        return r;
    }
    std::vector<u64> offsets(static_cast<usize>(count + 1));
    std::vector<u16> sizes(dax ? static_cast<usize>(count) : 0);
    std::vector<u8> high(static_cast<usize>(count), 0);
    std::vector<u8> block(block_bytes);
    const u32 align = u32{1} << shift;
    std::vector<u8> padding(align, 0);
    for (u64 i = 0; i < count; ++i) {
        if (is_cancelled(cancel)) {
            return cancelled();
        }
        const usize used = static_cast<usize>(std::min<u64>(block_bytes, size - i * block_bytes));
        std::fill(block.begin() + static_cast<std::ptrdiff_t>(used), block.end(), u8{0});
        if (auto r = source.read_bytes(i * block_bytes, std::span<u8>(block).first(used)); !r.ok()) {
            return r;
        }
        const std::span<const u8> plain(block.data(), dax ? block_bytes : used);
        // Pad to the alignment of the index shift.
        if (out.size() % align != 0) {
            if (auto r = out.append(std::span<const u8>(padding).first(static_cast<usize>(align - out.size() % align)));
                !r.ok()) {
                return r;
            }
        }
        offsets[static_cast<usize>(i)] = out.size();
        std::vector<u8> packed;
        bool use_plain = true;
        bool lz4 = false;
        if (options.format == PackedFormat::zso) {
            packed = lz4_compress(plain);
            lz4 = true;
            use_plain = packed.size() + align >= plain.size();
        } else {
            auto d = deflate_block(plain, dax ? DeflateWrap::zlib : DeflateWrap::raw, options.level);
            if (!d.ok()) {
                return d.error();
            }
            packed = std::move(d).value();
            if (options.cso_version >= 2 && !dax) {
                auto l = lz4_compress(plain);
                if (l.size() < packed.size()) {
                    packed = std::move(l);
                    lz4 = true;
                }
            }
            // A plain block must be stored when the compressed one is not smaller (CSO 2 requires this rule).
            use_plain = !dax && packed.size() + align >= block_bytes;
        }
        const std::span<const u8> stored =
            use_plain ? std::span<const u8>(block.data(), block_bytes) : std::span<const u8>(packed);
        if (auto r =
                out.append(use_plain && !dax ? stored.first(options.cso_version >= 2 ? block_bytes : used) : stored);
            !r.ok()) {
            return r;
        }
        if (dax) {
            sizes[static_cast<usize>(i)] = static_cast<u16>(stored.size());
        } else if (options.format == PackedFormat::zso || options.cso_version < 2) {
            high[static_cast<usize>(i)] = use_plain ? 1 : 0;
        } else {
            high[static_cast<usize>(i)] = !use_plain && lz4 ? 1 : 0;
        }
        report(progress, i + 1, count);
    }
    if (out.size() % align != 0) {
        if (auto r = out.append(std::span<const u8>(padding).first(static_cast<usize>(align - out.size() % align)));
            !r.ok()) {
            return r;
        }
    }
    offsets[static_cast<usize>(count)] = out.size();
    std::vector<u8> head(static_cast<usize>(header + table), 0);
    if (dax) {
        std::memcpy(head.data(), "DAX\0", 4);
        put_le(&head[4], size & 0xFFFFFFFFU, 4);
        put_le(&head[8], wide ? 2 : 1, 4);
        put_le(&head[12], 0, 4);  // No areas of plain frames: each frame is a zlib stream.
        if (wide) {
            put_le(&head[16], size >> 32U, 4);
        }
        const u64 ob = wide ? 8 : 4;
        for (u64 i = 0; i < count; ++i) {
            put_le(&head[static_cast<usize>(32 + i * ob)], offsets[static_cast<usize>(i)], static_cast<usize>(ob));
            put_le(&head[static_cast<usize>(32 + count * ob + i * 2)], sizes[static_cast<usize>(i)], 2);
        }
    } else {
        std::memcpy(head.data(), options.format == PackedFormat::zso ? "ZISO" : "CISO", 4);
        put_le(&head[4], 24, 4);
        put_le(&head[8], size, 8);
        put_le(&head[16], block_bytes, 4);
        head[20] = options.format == PackedFormat::zso ? 1 : std::max<u8>(1, options.cso_version);
        head[21] = shift;
        for (u64 i = 0; i <= count; ++i) {
            u64 v = offsets[static_cast<usize>(i)] >> shift;
            if (i < count && high[static_cast<usize>(i)] != 0) {
                v |= 0x80000000U;
            }
            put_le(&head[static_cast<usize>(24 + i * 4)], v, 4);
        }
    }
    return out.write_at(0, head);
}

}  // namespace

/// The byte size of a ByteSource, else all blocks.
u64 source_bytes(const BlockSource& source) noexcept {
    if (const auto* b = dynamic_cast<const ByteSource*>(&source)) {
        return b->byte_size();
    }
    return source.block_count() * source.block_size();
}

}  // namespace detail

using namespace detail;

/// The names of the formats.
const char* to_string(PackedFormat format) noexcept {
    switch (format) {
        case PackedFormat::cso: return "CSO";
        case PackedFormat::zso: return "ZSO";
        case PackedFormat::jso: return "JSO";
        case PackedFormat::dax: return "DAX";
        case PackedFormat::isz: return "ISZ";
        case PackedFormat::gzip: return "gzip";
        case PackedFormat::bzip2: return "bzip2";
        case PackedFormat::zip: return "ZIP";
        case PackedFormat::gcz: return "GCZ";
        case PackedFormat::wbfs: return "WBFS";
        case PackedFormat::nintendo_ciso: return "Nintendo CISO";
        case PackedFormat::wux: return "WUX";
        case PackedFormat::wia: return "WIA";
        case PackedFormat::rvz: return "RVZ";
        case PackedFormat::chd: return "CHD";
        case PackedFormat::unknown: break;
    }
    return "Unknown";
}

/// The signatures at byte 0.
PackedFormat detect_packed_format(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<u8, 4> m{};
    in.read(reinterpret_cast<char*>(m.data()), 4);
    if (!in) {
        return PackedFormat::unknown;
    }
    if (const auto game = detect_game_container(file); game != PackedFormat::unknown) {
        return game;
    }
    if (is_chd(file)) {
        return PackedFormat::chd;
    }
    if (std::memcmp(m.data(), "CISO", 4) == 0) {
        return PackedFormat::cso;
    }
    if (std::memcmp(m.data(), "ZISO", 4) == 0) {
        return PackedFormat::zso;
    }
    if (std::memcmp(m.data(), "JISO", 4) == 0) {
        return PackedFormat::jso;
    }
    if (std::memcmp(m.data(), "DAX\0", 4) == 0) {
        return PackedFormat::dax;
    }
    if (std::memcmp(m.data(), "IsZ!", 4) == 0) {
        return PackedFormat::isz;
    }
    if (m[0] == 0x1F && m[1] == 0x8B && m[2] == 8) {
        return PackedFormat::gzip;
    }
    if (m[0] == 'B' && m[1] == 'Z' && m[2] == 'h' && m[3] >= '1' && m[3] <= '9') {
        return PackedFormat::bzip2;
    }
    if (m[0] == 'P' && m[1] == 'K' && ((m[2] == 3 && m[3] == 4) || (m[2] == 5 && m[3] == 6))) {
        return PackedFormat::zip;
    }
    return PackedFormat::unknown;
}

/// Opens the file with the reader of its signature, then selects the block size.
Result<std::unique_ptr<BlockSource>> open_packed_source(const std::filesystem::path& file) {
    const PackedFormat format = detect_packed_format(file);
    auto opened = RandomFile::open(file);
    if (!opened.ok()) {
        return opened.error();
    }
    auto f = std::move(opened).value();
    Result<std::unique_ptr<PackedByteSource>> source =
        fail(ErrorCode::parse, name_of(file) + " is not a compressed image");
    switch (format) {
        case PackedFormat::cso:
        case PackedFormat::zso: source = open_cso(std::move(f), format); break;
        case PackedFormat::jso: source = open_jso(std::move(f)); break;
        case PackedFormat::dax: source = open_dax(std::move(f)); break;
        case PackedFormat::isz: source = open_isz(std::move(f)); break;
        case PackedFormat::gzip: source = open_gzip(std::move(f)); break;
        case PackedFormat::bzip2: source = open_bzip2(std::move(f)); break;
        case PackedFormat::zip: source = open_zip(std::move(f)); break;
        case PackedFormat::gcz:
        case PackedFormat::wbfs:
        case PackedFormat::nintendo_ciso:
        case PackedFormat::wux:
        case PackedFormat::wia:
        case PackedFormat::rvz: source = open_game_container(std::move(f), format); break;
        case PackedFormat::chd: source = open_chd(std::move(f)); break;
        case PackedFormat::unknown: break;
    }
    if (!source.ok()) {
        return source.error();
    }
    auto s = std::move(source).value();
    if (auto r = s->pick_block_size(); !r.ok()) {
        return r.error();
    }
    return std::unique_ptr<BlockSource>(std::move(s));
}

/// A dynamic cast to the source of this file.
const PackedInfo* packed_info(const BlockSource& source) noexcept {
    const auto* p = dynamic_cast<const PackedByteSource*>(&source);
    return p == nullptr ? nullptr : &p->info();
}

/// The source as one track.
Result<std::unique_ptr<DiscImage>> open_packed_image(const std::filesystem::path& file) {
    auto source = open_packed_source(file);
    if (!source.ok()) {
        return source.error();
    }
    return disc_image_of_source(std::shared_ptr<BlockSource>(std::move(source).value()), file);
}

/// Each format to its writer, through a temporary file.
Result<void> write_packed_image(const std::filesystem::path& file, BlockSource& source, const PackOptions& options,
                                const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    switch (options.format) {
        case PackedFormat::cso:
        case PackedFormat::zso:
        case PackedFormat::dax:
        case PackedFormat::gzip:
        case PackedFormat::bzip2:
        case PackedFormat::zip: break;
        default:
            return fail(ErrorCode::invalid_argument,
                        std::string("Dub cannot write ") + to_string(options.format) + " images");
    }
    if (options.format == PackedFormat::bzip2 && !have_bzip2()) {
        return fail(ErrorCode::unsupported, "This build has no bzip2");
    }
    if (options.format != PackedFormat::zso && options.format != PackedFormat::bzip2 && !have_zlib()) {
        return fail(ErrorCode::unsupported, "This build has no zlib");
    }
    auto created = OutputFile::create(file);
    if (!created.ok()) {
        return created.error();
    }
    auto& out = *created.value();
    PackOptions o = options;
    if (o.inner_name.empty()) {
        o.inner_name = file.filename();
        o.inner_name.replace_extension();
        if (!o.inner_name.has_extension()) {
            o.inner_name += ".iso";
        }
    }
    Result<void> r;
    switch (o.format) {
        case PackedFormat::gzip: r = write_gzip(out, source, o, progress, cancel); break;
        case PackedFormat::bzip2: r = write_bzip2(out, source, o, progress, cancel); break;
        case PackedFormat::zip: r = write_zip(out, source, o, progress, cancel); break;
        default: r = write_table(out, source, o, progress, cancel); break;
    }
    if (!r.ok()) {
        return r;
    }
    if (auto c = out.commit(); !c.ok()) {
        return c;
    }
    report(progress, 1, 1);
    return {};
}

/// The first data track through its 2048-byte user data.
Result<void> write_packed_image(const std::filesystem::path& file, DiscImage& image, const PackOptions& options,
                                const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].mode != TrackMode::audio) {
            auto source = image.track_source(i);
            if (!source.ok()) {
                return source.error();
            }
            return write_packed_image(file, *source.value(), options, progress, cancel);
        }
    }
    return fail(ErrorCode::invalid_argument, "The image has no data track for a compressed image");
}

}  // namespace dc::fs

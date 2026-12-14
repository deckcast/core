// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The SquashFS reader (version 4.0), from the public format description "Squashfs Binary Format" of the
// squashfs-tools-ng project (doc/format.adoc, after the on-line description by Zachary Dremann). No reader source code
// was read. The section names in the comments are the names of that document.

#include "archive_internal.hpp"
#include "codecs.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#if DC_FS_HAVE_LZMA
#include <lzma.h>
#endif
#if DC_FS_HAVE_ZSTD
#include <zstd.h>
#endif

namespace dc::fs::detail {

namespace {

/// The magic number "hsqs" ("The Superblock").
constexpr u32 kMagic = 0x73717368;
/// The bytes of the superblock.
constexpr usize kSuperBlock = 96;
/// The largest expanded metadata block ("Packing Metadata").
constexpr usize kMetaBlock = 8192;
/// The bit of a data block size that marks a stored block ("Data and Fragment Blocks").
constexpr u32 kStoredBlock = 1U << 24;
/// A table location that is not there, and a fragment index that is not used.
constexpr u64 kNone = ~u64{0};
/// The most folders in a path.
constexpr usize kMaxDepth = 256;

/// Reads a little-endian 16-bit value.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8));
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

/// Reads a little-endian 64-bit value.
u64 le64(const u8* p) noexcept {
    return static_cast<u64>(le32(p)) | (static_cast<u64>(le32(p + 4)) << 32);
}

/// Gives a parse error for damaged SquashFS data.
Error bad_data(const std::string& what) {
    return Error{ErrorCode::parse, "The SquashFS image is damaged: " + what};
}

/// The compressors of the superblock.
enum class Compressor : u16 {
    gzip = 1,  ///< zlib streams.
    lzma = 2,  ///< LZMA version 1 (the .lzma form).
    lzo = 3,   ///< LZO1X.
    xz = 4,    ///< LZMA version 2 in an xz stream.
    lz4 = 5,   ///< LZ4 blocks.
    zstd = 6,  ///< Zstandard frames.
};

/// Gives the name of a compressor.
const char* compressor_name(Compressor c) noexcept {
    switch (c) {
        case Compressor::gzip: return "gzip";
        case Compressor::lzma: return "LZMA";
        case Compressor::lzo: return "LZO";
        case Compressor::xz: return "xz";
        case Compressor::lz4: return "LZ4";
        case Compressor::zstd: return "zstd";
    }
    return "?";
}

/// Expands an LZMA or xz stream into out with liblzma. Gives the bytes written.
Result<usize> expand_xz(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_LZMA
    lzma_stream stream = LZMA_STREAM_INIT;
    if (lzma_auto_decoder(&stream, u64{256} << 20, 0) != LZMA_OK) {
        return fail(ErrorCode::io, "Cannot start the LZMA decoder");
    }
    stream.next_in = in.data();
    stream.avail_in = in.size();
    stream.next_out = out.data();
    stream.avail_out = out.size();
    const lzma_ret ret = lzma_code(&stream, LZMA_FINISH);
    const usize written = out.size() - stream.avail_out;
    lzma_end(&stream);
    if (ret != LZMA_STREAM_END && !(ret == LZMA_OK && stream.avail_in == 0)) {
        return bad_data("an LZMA block does not expand");
    }
    return written;
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no LZMA decoder for the SquashFS image");
#endif
}

/// Expands a Zstandard frame into out. Gives the bytes written.
Result<usize> expand_zstd(std::span<const u8> in, std::span<u8> out) {
#if DC_FS_HAVE_ZSTD
    const usize n = ZSTD_decompress(out.data(), out.size(), in.data(), in.size());
    if (ZSTD_isError(n) != 0U) {
        return bad_data("a zstd block does not expand");
    }
    return n;
#else
    (void)in;
    (void)out;
    return fail(ErrorCode::unsupported, "This build has no zstd decoder for the SquashFS image");
#endif
}

/// An expanded metadata block and the offset of the next block.
using MetaRef = std::pair<const std::vector<u8>*, u64>;

/// Where a file's data is ("File Inodes").
struct FileData {
    u64 start{0};              ///< The offset of the first data block.
    u64 size{0};               ///< The bytes of the file.
    u32 fragment{0xFFFFFFFF};  ///< The fragment index of the tail end, or 0xFFFFFFFF.
    u32 fragment_offset{0};    ///< The offset of the tail end in the expanded fragment block.
    u64 list_block{0};         ///< The metadata block (from the inode table start) of the block size list.
    u32 list_offset{0};        ///< The offset of the list in that expanded block.
    u64 blocks{0};             ///< The number of data blocks.
};

/// A SquashFS image as an archive: the folder tree, and the data of each file.
class SquashArchive final : public Archive {
public:
    /// Reads the superblock, the fragment table and the folder tree.
    static Result<std::unique_ptr<Archive>> open(std::unique_ptr<RandomFile> file, const ArchiveOptions& options) {
        auto out = std::unique_ptr<SquashArchive>(new SquashArchive(std::move(file), options));
        if (auto ok = out->load(); !ok) {
            return ok.error();
        }
        const auto moved = out->finish_entries();
        std::vector<FileData> data(out->entries_.size());
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] < data.size()) {
                data[moved[i]] = out->data_[i];
            }
        }
        out->data_ = std::move(data);
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads from the data blocks and the fragment of a file.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size() || entries_[index].folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of the SquashFS image");
        }
        const FileData& f = data_[index];
        if (fork != ArchiveFork::data || offset >= f.size || out.empty()) {
            return usize{0};
        }
        if (auto ok = load_list(index); !ok) {
            return ok.error();
        }
        usize done = 0;
        while (done < out.size() && offset < f.size) {
            const u64 block = offset / block_size_;
            const u64 in_block = offset % block_size_;
            std::span<const u8> bytes;
            if (block < f.blocks) {
                auto b = data_block(block);
                if (!b) {
                    return b.error();
                }
                bytes = b.value();
            } else {
                auto b = fragment_bytes(f);
                if (!b) {
                    return b.error();
                }
                bytes = b.value();
            }
            const u64 want = std::min<u64>({out.size() - done, f.size - offset, block_size_ - in_block});
            const usize n = static_cast<usize>(want);
            for (usize k = 0; k < n; ++k) {
                // A block that expands to fewer bytes is filled with zeros ("Data and Fragment Blocks").
                const u64 at = in_block + k;
                out[done + k] = at < bytes.size() ? bytes[static_cast<usize>(at)] : u8{0};
            }
            done += n;
            offset += want;
        }
        return done;
    }

private:
    /// Keeps the file.
    SquashArchive(std::unique_ptr<RandomFile> file, const ArchiveOptions& options)
        : file_(std::move(file)), options_(options) {}

    /// Expands one block of bytes of the compressor into out. Gives the bytes written.
    Result<usize> expand(std::span<const u8> in, std::span<u8> out) const {
        switch (compressor_) {
            case Compressor::gzip: return inflate_block(in, out, DeflateWrap::zlib);
            case Compressor::lzma:
            case Compressor::xz: return expand_xz(in, out);
            case Compressor::lzo: return lzo1x_decompress(in, out);
            case Compressor::lz4: return lz4_decompress(in, out);
            case Compressor::zstd: return expand_zstd(in, out);
        }
        return fail(ErrorCode::unsupported, "The SquashFS image uses an unknown compressor");
    }

    /// Reads the metadata block at an offset of the file ("Packing Metadata"). Gives the expanded block and the offset
    /// of the next block. The last blocks are kept.
    Result<MetaRef> meta(u64 at) {
        if (auto it = meta_cache_.find(at); it != meta_cache_.end()) {
            return MetaRef{&it->second.first, it->second.second};
        }
        if (at > bytes_used_ || bytes_used_ - at < 2) {
            return bad_data("a metadata block is outside the image");
        }
        std::array<u8, 2> h{};
        if (auto ok = file_->read(at, h); !ok) {
            return ok.error();
        }
        const u16 header = le16(h.data());
        const usize size = header & 0x7FFFU;
        if (size == 0 || size > kMetaBlock || at + 2 + size > bytes_used_) {
            return bad_data("a metadata block has a wrong size");
        }
        std::vector<u8> packed(size);
        if (auto ok = file_->read(at + 2, packed); !ok) {
            return ok.error();
        }
        std::vector<u8> block;
        if ((header & 0x8000U) != 0) {
            block = std::move(packed);
        } else {
            block.resize(kMetaBlock);
            auto n = expand(packed, block);
            if (!n) {
                return n.error();
            }
            block.resize(n.value());
        }
        if (meta_cache_.size() >= 64) {
            meta_cache_.clear();
        }
        auto [it, added] = meta_cache_.emplace(at, std::pair{std::move(block), at + 2 + size});
        (void)added;
        return MetaRef{&it->second.first, it->second.second};
    }

    /// Reads bytes of a metadata stream: from a block at an offset of the file and an offset in the expanded block.
    /// The block and the offset move to the end of the bytes read; entries can cross the end of a block.
    Result<void> meta_read(u64& block, u32& offset, std::span<u8> out) {
        usize done = 0;
        while (done < out.size()) {
            auto m = meta(block);
            if (!m) {
                return m.error();
            }
            const std::vector<u8>& bytes = *m.value().first;
            if (offset >= bytes.size()) {
                if (offset != bytes.size() || bytes.size() != kMetaBlock) {
                    return bad_data("an offset is outside its metadata block");
                }
                block = m.value().second;
                offset = 0;
                continue;
            }
            const usize n = std::min(out.size() - done, bytes.size() - offset);
            std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), n,
                        out.begin() + static_cast<std::ptrdiff_t>(done));
            done += n;
            offset += static_cast<u32>(n);
        }
        return {};
    }

    /// Reads the superblock, the fragment table and the tree.
    Result<void> load() {
        std::array<u8, kSuperBlock> s{};
        if (file_->size() < kSuperBlock) {
            return fail(ErrorCode::parse, "The file is too small for a SquashFS image");
        }
        if (auto ok = file_->read(0, s); !ok) {
            return ok.error();
        }
        if (le32(s.data()) != kMagic) {
            return fail(ErrorCode::parse, "The file is not a SquashFS image");
        }
        if (le16(&s[28]) != 4) {
            return fail(ErrorCode::unsupported,
                        "The SquashFS image has version " + std::to_string(le16(&s[28])) + ", and only 4 is read");
        }
        block_size_ = le32(&s[12]);
        const u16 block_log = le16(&s[22]);
        if (block_log < 12 || block_log > 20 || block_size_ != (u32{1} << block_log)) {
            return bad_data("the block size is not valid");
        }
        const u16 compressor = le16(&s[20]);
        if (compressor < 1 || compressor > 6) {
            return fail(ErrorCode::unsupported, "The SquashFS image uses an unknown compressor");
        }
        compressor_ = static_cast<Compressor>(compressor);
        info_.format = ArchiveFormat::squashfs;
        info_.filters.emplace_back(compressor_name(compressor_));
        bytes_used_ = std::min<u64>(le64(&s[40]), file_->size());
        inode_table_ = le64(&s[64]);
        dir_table_ = le64(&s[72]);
        const u64 fragment_table = le64(&s[80]);
        const u32 fragments = le32(&s[16]);
        if (inode_table_ >= bytes_used_ || dir_table_ >= bytes_used_ || inode_table_ > dir_table_) {
            return bad_data("the inode or directory table is outside the image");
        }
        if (fragments > 0 && fragment_table != kNone) {
            if (auto ok = load_fragments(fragment_table, fragments); !ok) {
                return ok;
            }
        }
        return load_tree(le64(&s[32]));
    }

    /// Reads the fragment table: the location list, then the metadata blocks ("Fragment Table").
    Result<void> load_fragments(u64 table, u32 count) {
        const u64 blocks = (u64{count} * 16 + kMetaBlock - 1) / kMetaBlock;
        if (table > bytes_used_ || blocks * 8 > bytes_used_ - table) {
            return bad_data("the fragment table is outside the image");
        }
        std::vector<u8> list(static_cast<usize>(blocks * 8));
        if (auto ok = file_->read(table, list); !ok) {
            return ok.error();
        }
        fragments_.reserve(count);
        for (u64 b = 0; b < blocks; ++b) {
            u64 at = le64(&list[static_cast<usize>(b * 8)]);
            u32 offset = 0;
            const u64 here = std::min<u64>(count - b * 512, 512);
            for (u64 i = 0; i < here; ++i) {
                std::array<u8, 16> e{};
                if (auto ok = meta_read(at, offset, e); !ok) {
                    return ok;
                }
                fragments_.emplace_back(le64(e.data()), le32(&e[8]));
            }
        }
        return {};
    }

    /// Walks the tree from the root folder ("Directory Table"). Each folder is read once.
    Result<void> load_tree(u64 root) {
        struct Todo {
            u64 inode;         // The reference of the folder inode.
            std::string path;  // The path of the folder ("" for the root).
            usize depth;       // The folders above it.
        };
        std::vector<Todo> todo{{root, "", 0}};
        std::set<u64> seen;
        while (!todo.empty()) {
            Todo t = std::move(todo.back());
            todo.pop_back();
            if (!seen.insert(t.inode).second) {
                return bad_data("a folder is in itself");
            }
            u64 block = inode_table_ + (t.inode >> 16);
            u32 offset = static_cast<u32>(t.inode & 0xFFFF);
            std::array<u8, 16> h{};
            if (auto ok = meta_read(block, offset, h); !ok) {
                return ok;
            }
            const u16 type = le16(h.data());
            u64 list_block = 0;
            u32 list_offset = 0;
            u64 list_size = 0;
            std::array<u8, 24> d{};
            if (type == 1) {
                if (auto ok = meta_read(block, offset, std::span<u8>(d).first(16)); !ok) {
                    return ok;
                }
                list_block = le32(d.data());
                list_size = le16(&d[8]);
                list_offset = le16(&d[10]);
            } else if (type == 8) {
                if (auto ok = meta_read(block, offset, d); !ok) {
                    return ok;
                }
                list_size = le32(&d[4]);
                list_block = le32(&d[8]);
                list_offset = le16(&d[18]);
            } else {
                return bad_data("a folder entry names an inode that is not a folder");
            }
            if (!t.path.empty()) {
                ArchiveEntry e;
                e.path = t.path;
                e.folder = true;
                e.mode = 0040000U | (le16(&h[2]) & 07777U);
                e.modified = date_from_unix(le32(&h[8]));
                if (auto ok = add(std::move(e), {}); !ok) {
                    return ok;
                }
            }
            // The listing size is 3 bytes larger than the listing; a size below 4 is an empty folder.
            if (list_size < 4) {
                continue;
            }
            if (auto ok = load_listing(dir_table_ + list_block, list_offset, list_size - 3, t.path, t.depth, todo);
                !ok) {
                return ok;
            }
        }
        return {};
    }

    /// Reads the listing of one folder: runs of entries, each after a header.
    template <typename Todo>
    Result<void> load_listing(u64 block, u32 offset, u64 size, const std::string& path, usize depth,
                              std::vector<Todo>& todo) {
        u64 read = 0;
        while (read + 12 <= size) {
            std::array<u8, 12> h{};
            if (auto ok = meta_read(block, offset, h); !ok) {
                return ok;
            }
            read += 12;
            const u64 count = u64{le32(h.data())} + 1;
            const u64 start = le32(&h[4]);
            if (count > 256) {
                return bad_data("a folder header names more than 256 entries");
            }
            for (u64 i = 0; i < count; ++i) {
                std::array<u8, 8> e{};
                if (read + 8 > size) {
                    return bad_data("a folder listing is cut off");
                }
                if (auto ok = meta_read(block, offset, e); !ok) {
                    return ok;
                }
                const usize name_size = usize{le16(&e[6])} + 1;
                read += 8 + name_size;
                if (read > size || name_size > 256) {
                    return bad_data("a folder listing is cut off");
                }
                std::string name(name_size, '\0');
                if (auto ok = meta_read(block, offset, std::span<u8>(reinterpret_cast<u8*>(name.data()), name_size));
                    !ok) {
                    return ok;
                }
                if (name == "." || name == ".." || name.find('/') != std::string::npos) {
                    return bad_data("a folder entry has a name that is not valid");
                }
                const u64 inode = (start << 16) | le16(e.data());
                const std::string child = path.empty() ? name : path + "/" + name;
                const u16 type = le16(&e[4]);
                if (type == 1) {
                    if (depth + 1 > kMaxDepth) {
                        return bad_data("the folders are too deep");
                    }
                    todo.push_back({inode, child, depth + 1});
                    continue;
                }
                if (auto ok = load_inode(inode, child); !ok) {
                    return ok;
                }
            }
        }
        return {};
    }

    /// Reads the inode of an entry that is not a folder ("Inode Table").
    Result<void> load_inode(u64 inode, const std::string& path) {
        u64 block = inode_table_ + (inode >> 16);
        u32 offset = static_cast<u32>(inode & 0xFFFF);
        std::array<u8, 16> h{};
        if (auto ok = meta_read(block, offset, h); !ok) {
            return ok;
        }
        const u16 type = le16(h.data());
        ArchiveEntry e;
        e.path = path;
        e.modified = date_from_unix(le32(&h[8]));
        const u32 permissions = le16(&h[2]) & 07777U;
        FileData f;
        if (type == 2 || type == 9) {
            std::array<u8, 40> d{};
            const usize n = type == 2 ? 16 : 40;
            if (auto ok = meta_read(block, offset, std::span<u8>(d).first(n)); !ok) {
                return ok;
            }
            if (type == 2) {
                f.start = le32(d.data());
                f.fragment = le32(&d[4]);
                f.fragment_offset = le32(&d[8]);
                f.size = le32(&d[12]);
            } else {
                f.start = le64(d.data());
                f.size = le64(&d[8]);
                f.fragment = le32(&d[28]);
                f.fragment_offset = le32(&d[32]);
            }
            const bool tail = f.fragment != 0xFFFFFFFF;
            f.blocks = tail ? f.size / block_size_ : (f.size + block_size_ - 1) / block_size_;
            if (tail && (f.fragment >= fragments_.size() || f.fragment_offset >= block_size_)) {
                return bad_data("a file names a fragment that is not there");
            }
            f.list_block = block;
            f.list_offset = offset;
            e.size = f.size;
            e.mode = 0100000U | permissions;
        } else if (type == 3 || type == 10) {
            std::array<u8, 8> d{};
            if (auto ok = meta_read(block, offset, d); !ok) {
                return ok;
            }
            const u32 size = le32(&d[4]);
            if (size > 4096) {
                return bad_data("a symbolic link target is too long");
            }
            e.link.resize(size);
            if (auto ok = meta_read(block, offset, std::span<u8>(reinterpret_cast<u8*>(e.link.data()), size)); !ok) {
                return ok;
            }
            e.mode = 0120000U | permissions;
        } else if (type >= 4 && type <= 14 && type != 8) {
            // Devices, named pipes and sockets: entries with no data.
            static constexpr std::array<u32, 4> kTypes{0060000U, 0020000U, 0010000U, 0140000U};
            e.mode = kTypes[static_cast<usize>((type > 7 ? type - 7 : type) - 4)] | permissions;
        } else {
            return bad_data("an inode has an unknown type");
        }
        return add(std::move(e), f);
    }

    /// Adds an entry with its file data.
    Result<void> add(ArchiveEntry e, const FileData& f) {
        if (entries_.size() >= options_.max_entries) {
            return fail(ErrorCode::parse, "The SquashFS image has too many entries");
        }
        entries_.push_back(std::move(e));
        data_.push_back(f);
        return {};
    }

    /// Reads the block size list of a file, and the offset of each block. The list of the last file is kept.
    Result<void> load_list(usize index) {
        if (list_index_ == index) {
            return {};
        }
        const FileData& f = data_[index];
        // Each block of the list takes 4 bytes of the inode table, so the list cannot be longer than the image.
        if (f.blocks > bytes_used_ / 4 + 1) {
            return bad_data("a file has more blocks than the image can hold");
        }
        std::vector<u8> raw(static_cast<usize>(f.blocks * 4));
        u64 block = f.list_block;
        u32 offset = f.list_offset;
        if (auto ok = meta_read(block, offset, raw); !ok) {
            return ok;
        }
        list_.resize(static_cast<usize>(f.blocks));
        offsets_.resize(static_cast<usize>(f.blocks));
        u64 at = f.start;
        for (usize i = 0; i < list_.size(); ++i) {
            list_[i] = le32(&raw[i * 4]);
            offsets_[i] = at;
            at += list_[i] & (kStoredBlock - 1);
        }
        list_index_ = index;
        return {};
    }

    /// Reads and expands a block (a data block or a fragment block) at an offset with its size word. The last block
    /// is kept. A size of 0 is a block of zeros (a sparse file).
    Result<std::span<const u8>> block_at(u64 at, u32 size_word) {
        const u32 size = size_word & (kStoredBlock - 1);
        if (size == 0) {
            return std::span<const u8>();
        }
        if (cached_at_ == at && cached_word_ == size_word) {
            return std::span<const u8>(cached_);
        }
        if (size > block_size_ || at > bytes_used_ || size > bytes_used_ - at) {
            return bad_data("a data block is outside the image");
        }
        std::vector<u8> packed(size);
        if (auto ok = file_->read(at, packed); !ok) {
            return ok.error();
        }
        if ((size_word & kStoredBlock) != 0) {
            cached_ = std::move(packed);
        } else {
            cached_.resize(block_size_);
            auto n = expand(packed, cached_);
            if (!n) {
                cached_at_ = kNone;
                return n.error();
            }
            cached_.resize(n.value());
        }
        cached_at_ = at;
        cached_word_ = size_word;
        return std::span<const u8>(cached_);
    }

    /// Gives the expanded bytes of a data block of the file of list_.
    Result<std::span<const u8>> data_block(u64 block) {
        return block_at(offsets_[static_cast<usize>(block)], list_[static_cast<usize>(block)]);
    }

    /// Gives the tail end of a file in its fragment block.
    Result<std::span<const u8>> fragment_bytes(const FileData& f) {
        if (f.fragment == 0xFFFFFFFF) {
            return std::span<const u8>();
        }
        const auto& [at, word] = fragments_[f.fragment];
        auto b = block_at(at, word);
        if (!b) {
            return b.error();
        }
        const std::span<const u8> all = b.value();
        const u64 tail = f.size % block_size_;
        if (all.empty()) {
            return all;
        }
        if (f.fragment_offset + tail > all.size()) {
            return bad_data("a tail end is outside its fragment block");
        }
        return all.subspan(f.fragment_offset, static_cast<usize>(tail));
    }

    std::unique_ptr<RandomFile> file_;
    ArchiveOptions options_;
    Compressor compressor_{Compressor::gzip};
    u32 block_size_{0};
    u64 bytes_used_{0};
    u64 inode_table_{0};
    u64 dir_table_{0};
    std::vector<std::pair<u64, u32>> fragments_;                 // The offset and size word of each fragment block.
    std::vector<FileData> data_;                                 // By entry.
    std::map<u64, std::pair<std::vector<u8>, u64>> meta_cache_;  // Expanded metadata blocks and the next offset.
    usize list_index_{~usize{0}};                                // The file of list_ and offsets_.
    std::vector<u32> list_;                                      // The size words of its blocks.
    std::vector<u64> offsets_;                                   // The offsets of its blocks.
    std::vector<u8> cached_;                                     // The last expanded block.
    u64 cached_at_{kNone};                                       // Its offset.
    u32 cached_word_{0};                                         // Its size word.
};

}  // namespace

/// Checks the magic number and the major version.
bool sniff_squashfs(std::span<const u8> head) noexcept {
    return head.size() >= kSuperBlock && le32(head.data()) == kMagic && le16(&head[28]) == 4;
}

/// Opens the file and reads the image.
Result<std::unique_ptr<Archive>> open_squashfs(const std::filesystem::path& file, const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    return SquashArchive::open(std::move(opened.value()), options);
}

}  // namespace dc::fs::detail

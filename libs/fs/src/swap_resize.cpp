// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "le_bytes.hpp"
#include "volume_resize_internal.hpp"

#include <array>
#include <cstring>

namespace dc::fs::detail {
namespace {

using detail::le32;
using detail::put_le32;

/// The page sizes that a Linux swap area can have, as mkswap writes them.
constexpr std::array<u32, 4> kPageSizes{4096, 8192, 16384, 65536};
/// The fewest pages that mkswap accepts.
constexpr u64 kMinPages = 10;
/// The offset of the version, the last page and the count of bad pages in the header.
constexpr usize kVersionAt = 1024;
/// The offset of the last page.
constexpr usize kLastPageAt = 1028;
/// The offset of the count of bad pages.
constexpr usize kBadCountAt = 1032;
/// The offset of the list of bad pages.
constexpr usize kBadListAt = 1536;

/// A Linux swap area (version 1, "SWAPSPACE2"). The data in it is not kept by a reboot, so a resize only writes the
/// new last page into the header. The bad pages after the new end are taken out of the list.
class SwapResizer final : public ClusterResizer {
public:
    /// Keeps the drive, the place of the area and its page size.
    SwapResizer(RawDrive& drive, u64 offset, u64 bytes, u32 page) noexcept
        : ClusterResizer(drive, offset, bytes), page_(page) {}

    /// Reads the header page and marks it used.
    Result<void> load() override {
        header_.resize(page_);
        if (auto r = read_at(0, header_); !r.ok()) {
            return r.error();
        }
        if (le32(&header_[kVersionAt]) != 1) {
            return fail(ErrorCode::unsupported, "Only version 1 swap areas can be resized");
        }
        cluster_bytes_ = page_;
        pages_ = bytes_ / page_;
        used_ = ClusterMap(pages_);
        used_.set(0, true);
        return {};
    }

    /// Gives 10 pages to 2^32 pages (the last page is a 32-bit number).
    [[nodiscard]] ResizeLimits limits() const override {
        ResizeLimits l;
        l.file_system = "Linux swap";
        l.bytes = bytes_;
        l.min_bytes = kMinPages * page_;
        l.max_bytes = (u64{1} << 32U) * page_;
        l.used_bytes = page_;
        l.cluster_bytes = page_;
        return l;
    }

protected:
    /// Writes the new last page, and keeps only the bad pages before it.
    Result<void> apply(u64 new_bytes) override {
        pages_ = new_bytes / page_;
        used_.resize(pages_);
        put_le32(&header_[kLastPageAt], static_cast<u32>(pages_ - 1));
        const u32 bad = std::min<u32>(le32(&header_[kBadCountAt]), static_cast<u32>((page_ - kBadListAt - 10) / 4));
        u32 kept = 0;
        for (u32 i = 0; i < bad; ++i) {
            const u32 p = le32(&header_[kBadListAt + 4 * usize{i}]);
            if (p < pages_) {
                put_le32(&header_[kBadListAt + 4 * usize{kept++}], p);
            }
        }
        for (u32 i = kept; i < bad; ++i) {
            put_le32(&header_[kBadListAt + 4 * usize{i}], 0);
        }
        put_le32(&header_[kBadCountAt], kept);
        report(0.5);
        return write_at(0, header_);
    }

    /// Gives the pages of the area.
    [[nodiscard]] u64 cluster_count() const noexcept override { return pages_; }
    /// Gives the byte offset of a page.
    [[nodiscard]] u64 cluster_offset(u64 index) const noexcept override { return index * page_; }

private:
    u32 page_;
    u64 pages_{0};
    std::vector<u8> header_;
};

}  // namespace

/// Finds "SWAPSPACE2" at the end of the first page, for each page size.
std::unique_ptr<ClusterResizer> make_swap_resizer(RawDrive& drive, u64 offset, u64 bytes, std::span<const u8> head) {
    for (const u32 page : kPageSizes) {
        if (head.size() >= page && std::memcmp(&head[page - 10], "SWAPSPACE2", 10) == 0) {
            return std::make_unique<SwapResizer>(drive, offset, bytes, page);
        }
    }
    return nullptr;
}

}  // namespace dc::fs::detail

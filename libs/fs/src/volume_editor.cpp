// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "volume_editor.hpp"

#include <algorithm>

namespace dc::fs::detail {

namespace {

/// The bytes of data that one write to the drive takes at most.
constexpr u64 kWriteChunk = u64{4} << 20U;
/// The cache becomes empty after a write when it has more sectors than this.
constexpr usize kCacheSectors = 4096;

}  // namespace

/// Cuts the path at each '/'.
std::vector<std::string> path_names(std::string_view path) {
    std::vector<std::string> out;
    usize at = 0;
    while (at <= path.size()) {
        const usize slash = path.find('/', at);
        const usize end = slash == std::string_view::npos ? path.size() : slash;
        if (end > at) {
            out.emplace_back(path.substr(at, end - at));
        }
        if (slash == std::string_view::npos) {
            break;
        }
        at = slash + 1;
    }
    return out;
}

/// Joins the surrogate pairs and encodes each code point.
std::string utf8_of(const std::u16string& name) {
    std::string out;
    out.reserve(name.size());
    for (usize i = 0; i < name.size(); ++i) {
        u32 v = name[i];
        if (v >= 0xD800 && v < 0xDC00 && i + 1 < name.size() && name[i + 1] >= 0xDC00 && name[i + 1] < 0xE000) {
            v = 0x10000 + ((v - 0xD800) << 10U) + (name[++i] - 0xDC00U);
        }
        if (v < 0x80) {
            out += static_cast<char>(v);
        } else if (v < 0x800) {
            out += static_cast<char>(0xC0 | (v >> 6U));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else if (v < 0x10000) {
            out += static_cast<char>(0xE0 | (v >> 12U));
            out += static_cast<char>(0x80 | ((v >> 6U) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (v >> 18U));
            out += static_cast<char>(0x80 | ((v >> 12U) & 0x3F));
            out += static_cast<char>(0x80 | ((v >> 6U) & 0x3F));
            out += static_cast<char>(0x80 | (v & 0x3F));
        }
    }
    return out;
}

/// Checks the length and each byte of the name.
bool bad_windows_name(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == ".." || name.size() > 255) {
        return true;
    }
    return std::any_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 ||
               std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos;
    });
}

/// Removes the '/' at the end of the folder path and adds the name.
std::string child_path(std::string_view folder, std::string_view name) {
    std::string out(folder);
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    out += '/';
    out += name;
    return out;
}

/// Finds the sector in the cache, or reads it.
Result<u8*> VolumeEditor::bytes_at(u64 at) const {
    const u64 sector = at / sector_bytes_;
    if (sector == last_index_) {
        return last_bytes_ + (at % sector_bytes_);
    }
    auto it = sectors_.find(sector);
    if (it == sectors_.end()) {
        Sector s;
        s.bytes.resize(sector_bytes_);
        if (auto r = drive_.read(offset_ + sector * sector_bytes_, s.bytes); !r.ok()) {
            return r.error();
        }
        it = sectors_.emplace(sector, std::move(s)).first;
    }
    last_index_ = sector;
    last_bytes_ = it->second.bytes.data();
    return last_bytes_ + (at % sector_bytes_);
}

/// Adds the sector to the list of changed sectors once.
void VolumeEditor::mark(u64 index, Sector& sector) {
    if (!sector.dirty) {
        sector.dirty = true;
        dirty_.push_back(index);
    }
}

/// Marks the cached sector of the offset.
void VolumeEditor::touch(u64 at) {
    const auto it = sectors_.find(at / sector_bytes_);
    if (it != sectors_.end()) {
        mark(it->first, it->second);
    }
}

/// Sets each sector of the range to zeros in the cache: a new folder is read through the cache right after.
void VolumeEditor::clear_range(u64 at, u64 length) {
    for (u64 s = at / sector_bytes_; s < (at + length + sector_bytes_ - 1) / sector_bytes_; ++s) {
        Sector& sector = sectors_[s];
        sector.bytes.assign(sector_bytes_, 0);
        mark(s, sector);
    }
}

/// Erases the cached sectors of the range, which can be old copies of a freed folder.
void VolumeEditor::forget_range(u64 at, u64 length) {
    const u64 first = at / sector_bytes_;
    const u64 end = (at + length + sector_bytes_ - 1) / sector_bytes_;
    auto it = sectors_.lower_bound(first);
    if (it == sectors_.end() || it->first >= end) {
        return;
    }
    while (it != sectors_.end() && it->first < end) {
        if (it->second.dirty) {
            dirty_.erase(std::find(dirty_.begin(), dirty_.end(), it->first));
        }
        it = sectors_.erase(it);
    }
    last_index_ = ~u64{0};
    last_bytes_ = nullptr;
}

/// Sorts the changed sectors and writes each one.
Result<void> VolumeEditor::write_cached() {
    std::sort(dirty_.begin(), dirty_.end());
    for (const u64 index : dirty_) {
        Sector& cached = sectors_.at(index);
        if (auto r = drive_.write(offset_ + index * sector_bytes_, cached.bytes); !r.ok()) {
            return r;
        }
        cached.dirty = false;
    }
    dirty_.clear();
    if (sectors_.size() > kCacheSectors) {
        sectors_.clear();
        last_index_ = ~u64{0};
        last_bytes_ = nullptr;
    }
    return {};
}

/// Finds each run of next clusters and writes it in chunks; the end of the last cluster becomes zero.
Result<void> VolumeEditor::write_runs(std::span<const u32> clusters, u64 cluster_bytes, u64 size,
                                      const FileDataReader& read, const AddFileOptions& options) {
    const u64 per_chunk = std::max<u64>(1, kWriteChunk / cluster_bytes);
    std::vector<u8> buffer;
    u64 done = 0;
    usize i = 0;
    while (i < clusters.size()) {
        if (options.cancel != nullptr && options.cancel->load()) {
            return fail(ErrorCode::conflict, "The copy was stopped");
        }
        usize n = 1;
        while (i + n < clusters.size() && n < per_chunk && clusters[i + n] == clusters[i] + n) {
            ++n;
        }
        buffer.assign(static_cast<usize>(n * cluster_bytes), 0);
        const u64 take = std::min<u64>(buffer.size(), size - done);
        if (take > 0) {
            if (auto r = read(done, std::span<u8>(buffer).first(static_cast<usize>(take))); !r.ok()) {
                return r;
            }
        }
        const u64 at = cluster_offset(clusters[i]);
        forget_range(at, buffer.size());
        if (auto r = drive_.write(offset_ + at, buffer); !r.ok()) {
            return r;
        }
        done += take;
        i += n;
        if (options.progress) {
            options.progress(size == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(size));
        }
    }
    return {};
}

}  // namespace dc::fs::detail

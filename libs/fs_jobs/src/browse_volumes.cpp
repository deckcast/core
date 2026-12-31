// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "browse_volumes.hpp"

#include <deckcast/formats/akai_sample.hpp>
#include <deckcast/formats/cmi_voice.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/track_volume.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <unordered_map>
#include <utility>

namespace dc::fs_jobs::detail {

namespace {

/// The node ID of the root folder of an archive.
constexpr u64 kArchiveRoot = ~u64{0};
/// The bit of the node ID of the AppleDouble file ("._name") of the resource fork of an archive entry.
constexpr u64 kForkTwin = u64{1} << 32;
/// The bytes of the AppleDouble header of a resource fork: the header, two entries and the Finder info.
constexpr usize kAppleDoubleHeader = 26 + 2 * 12 + 32;

/// Makes the AppleDouble header (version 2) of a Macintosh file: the Finder info, then the resource fork, which comes
/// after the header.
std::array<u8, kAppleDoubleHeader> apple_double_header(const fs::ArchiveEntry& e) {
    std::array<u8, kAppleDoubleHeader> h{};
    /// Writes a big-endian 32-bit value.
    const auto put32 = [&h](usize at, u32 v) {
        for (usize i = 0; i < 4; ++i) {
            h[at + i] = static_cast<u8>(v >> (24 - 8 * i));
        }
    };
    put32(0, 0x00051607);
    put32(4, 0x00020000);
    h[25] = 2;
    put32(26, 9);  // Finder info
    put32(30, 50);
    put32(34, 32);
    put32(38, 2);  // Resource fork
    put32(42, static_cast<u32>(kAppleDoubleHeader));
    put32(46, static_cast<u32>(e.resource_size));
    std::copy_n(e.mac_type.begin(), std::min<usize>(4, e.mac_type.size()), h.begin() + 50);
    std::copy_n(e.mac_creator.begin(), std::min<usize>(4, e.mac_creator.size()), h.begin() + 54);
    h[58] = static_cast<u8>(e.finder_flags >> 8);
    h[59] = static_cast<u8>(e.finder_flags);
    return h;
}

/// The files and folders of an archive as a file system volume. A Macintosh file with a resource fork also gets a
/// hidden AppleDouble twin ("._name") that holds the fork, as macOS writes on volumes that have no forks.
class ArchiveVolume final : public fs::Volume {
public:
    /// Makes the volume of an open archive and finds the folder of each entry.
    explicit ArchiveVolume(std::unique_ptr<fs::Archive> archive) : archive_(std::move(archive)) {
        root_.folder = true;
        root_.id = kArchiveRoot;
        const auto& entries = archive_->entries();
        // The folder of each entry: its path without the last part, or the root (the last list).
        children_.assign(entries.size() + 1, {});
        std::unordered_map<std::string_view, usize> folders;
        for (usize i = 0; i < entries.size(); ++i) {
            if (entries[i].folder) {
                folders.emplace(entries[i].path, i);
            }
        }
        for (usize i = 0; i < entries.size(); ++i) {
            const std::string_view path = entries[i].path;
            const auto slash = path.rfind('/');
            usize parent = entries.size();
            if (slash != std::string_view::npos) {
                if (const auto it = folders.find(path.substr(0, slash)); it != folders.end()) {
                    parent = it->second;
                }
            }
            children_[parent].push_back(i);
        }
    }

    /// Lists the entries of a folder of the archive, each followed by its AppleDouble twin when it has a fork.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override {
        const usize at = folder.id == kArchiveRoot ? children_.size() - 1 : static_cast<usize>(folder.id);
        if (!folder.folder || at >= children_.size()) {
            return fail(ErrorCode::invalid_argument, "The entry is not a folder of the archive");
        }
        std::vector<fs::Entry> out;
        for (const usize i : children_[at]) {
            out.push_back(entry(i, false));
            if (archive_->entries()[i].resource_size > 0) {
                out.push_back(entry(i, true));
            }
        }
        return out;
    }

    /// Reads bytes of a file, or of the AppleDouble twin: the header, then the resource fork.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override {
        const auto index = static_cast<usize>(file.id & (kForkTwin - 1));
        if ((file.id & kForkTwin) == 0) {
            return archive_->read(index, offset, out);
        }
        usize done = 0;
        if (offset < kAppleDoubleHeader) {
            const auto header = apple_double_header(archive_->entries()[index]);
            done = std::min<usize>(out.size(), kAppleDoubleHeader - static_cast<usize>(offset));
            std::copy_n(header.begin() + static_cast<std::ptrdiff_t>(offset), done, out.begin());
        }
        if (done == out.size()) {
            return done;
        }
        auto n =
            archive_->read(index, offset + done - kAppleDoubleHeader, out.subspan(done), fs::ArchiveFork::resource);
        if (!n.ok()) {
            return n.error();
        }
        return done + n.value();
    }

private:
    /// Gives the file system entry of an archive entry. twin gives the AppleDouble file of its resource fork.
    [[nodiscard]] fs::Entry entry(usize index, bool twin) const {
        const fs::ArchiveEntry& a = archive_->entries()[index];
        fs::Entry e;
        const auto slash = a.path.rfind('/');
        e.name = slash == std::string::npos ? a.path : a.path.substr(slash + 1);
        e.folder = a.folder;
        e.hidden = (a.finder_flags & 0x4000) != 0;
        e.size = a.size;
        e.modified = a.modified;
        e.link = a.link;
        e.mode = a.mode;
        e.id = index;
        if (twin) {
            e.name = "._" + e.name;
            e.hidden = true;
            e.size = kAppleDoubleHeader + a.resource_size;
            e.link.clear();
            e.id = index | kForkTwin;
        }
        return e;
    }

    std::unique_ptr<fs::Archive> archive_;
    std::vector<std::vector<usize>> children_;  // The entries in each folder, by entry index. The last is the root.
};

/// The most parts of a split Ensoniq instrument that the browser joins.
constexpr u8 kMaxInstrumentParts = 16;

/// A volume whose Form 2, interleaved and CD-DA files read as RIFF files of raw sectors.
class RawFileVolume final : public fs::Volume {
public:
    /// Keeps the volume and the image.
    RawFileVolume(std::unique_ptr<fs::Volume> inner, fs::DiscImage& image) : inner_(std::move(inner)), image_(image) {
        root_ = inner_->root();
    }

    /// Lists a folder of the wrapped volume, with the size of the RIFF file for each raw file.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override {
        auto entries = inner_->list(folder);
        if (entries.ok()) {
            for (auto& e : entries.value()) {
                if (is_raw(e)) {
                    e.size = fs::kRawSectorHeaderBytes + u64{sectors_of(e)} * fs::kRawSectorBytes;
                }
            }
        }
        return entries;
    }

    /// Reads a raw file from the image, or another file from the wrapped volume.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override {
        if (!is_raw(file)) {
            return inner_->read(file, offset, out);
        }
        const u32 sectors = sectors_of(file);
        const auto header = (file.xa_attributes & fs::kXaAttrCdda) != 0 ? fs::wav_sector_header(sectors)
                                                                        : fs::cdxa_sector_header(sectors, file);
        return fs::read_raw_sector_file(image_, header, static_cast<s32>(file.extents.front().block), sectors, offset,
                                        out);
    }

private:
    /// Tells if the 2048-byte blocks of a file do not have all its data.
    static bool is_raw(const fs::Entry& e) noexcept {
        constexpr u16 kRaw = fs::kXaAttrForm2 | fs::kXaAttrInterleaved | fs::kXaAttrCdda;
        return !e.folder && e.extents.size() == 1 && (e.xa_attributes & kRaw) != 0;
    }

    /// Gives the sectors of a file. The record of the file counts 2048 bytes for each sector, also for Form 2.
    static u32 sectors_of(const fs::Entry& e) noexcept {
        return static_cast<u32>((e.extents.front().length + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes);
    }

    std::unique_ptr<fs::Volume> inner_;
    fs::DiscImage& image_;
};

}  // namespace

/// Splits a path such as "/PHOTOS/2026" into its parts. Empty parts and "." are left out.
std::vector<std::string> split_path(std::string_view path) {
    std::vector<std::string> parts;
    usize at = 0;
    while (at <= path.size()) {
        const usize end = std::min(path.find('/', at), path.size());
        const auto part = path.substr(at, end - at);
        if (!part.empty() && part != ".") {
            parts.emplace_back(part);
        }
        at = end + 1;
    }
    return parts;
}

/// Makes the wrapper of the volume.
std::unique_ptr<fs::Volume> make_raw_file_volume(std::unique_ptr<fs::Volume> volume, fs::DiscImage& image) {
    return std::make_unique<RawFileVolume>(std::move(volume), image);
}

/// Makes the volume of an open archive.
std::unique_ptr<fs::Volume> make_archive_volume(std::unique_ptr<fs::Archive> archive) {
    return std::make_unique<ArchiveVolume>(std::move(archive));
}

/// Opens an EPS, EPS-16 Plus or ASR instrument file of an Ensoniq volume as a sample bank, or gives nullptr for any
/// other file. When the instrument is the first part of a split instrument, it adds the next parts that next_part
/// finds. When a part is not found, it opens the parts that it has (the wavesamples that are fully in them).
std::unique_ptr<formats::SampleBank> open_ensoniq_bank(fs::Volume& volume, const fs::Entry& file,
                                                       const EnsoniqPartReader& next_part) {
    auto* ensoniq = dynamic_cast<fs::EnsoniqVolume*>(&volume);
    if (ensoniq == nullptr || ensoniq->info().family != fs::EnsoniqFamily::eps || file.size > kMaxInstrumentBytes) {
        return nullptr;
    }
    auto info = ensoniq->file_info(file);
    if (!info.ok() || info.value().type != formats::kEnsoniqInstrumentType || info.value().number > 1) {
        return nullptr;
    }
    std::vector<u8> data(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, data);
    if (!n.ok()) {
        return nullptr;
    }
    data.resize(n.value());
    auto instrument = formats::open_ensoniq_instrument(data, formats::EnsoniqParts::allow_first_part);
    // A file with the multi-file index 1 is the first part. Read the next parts until the instrument is whole.
    for (u8 part = 2; instrument.ok() && !instrument.value().complete() && info.value().number == 1 && next_part &&
                      part <= kMaxInstrumentParts;
         ++part) {
        auto more = next_part(file.name, info.value().type, part);
        if (!more || data.size() + more->size() > kMaxInstrumentBytes) {
            break;
        }
        data.insert(data.end(), more->begin(), more->end());
        auto joined = formats::open_ensoniq_instrument(data, formats::EnsoniqParts::allow_first_part);
        if (!joined.ok()) {
            break;
        }
        instrument = std::move(joined);
    }
    if (!instrument.ok()) {
        return nullptr;
    }
    return std::make_unique<formats::EnsoniqInstrument>(std::move(instrument.value()));
}

namespace {

/// Gives the sample family of an Akai file type: "S" (S900), "s" (S1000) or F3h (S3000), or nothing for another type.
std::optional<formats::AkaiSampleFamily> akai_sample_family(u8 type) noexcept {
    constexpr u8 kS3000Sample = 0xF3;
    switch (type) {
        case 'S': return formats::AkaiSampleFamily::s900;
        case 's': return formats::AkaiSampleFamily::s1000;
        case kS3000Sample: return formats::AkaiSampleFamily::s3000;
        default: return std::nullopt;
    }
}

}  // namespace

/// Opens a sample file of an Akai volume as a bank of one sample, or gives nullptr for any other file.
std::unique_ptr<formats::SampleBank> open_akai_bank(fs::Volume& volume, const fs::Entry& file) {
    auto* akai = dynamic_cast<fs::AkaiVolume*>(&volume);
    if (akai == nullptr) {
        return nullptr;
    }
    auto type = akai->file_type(file);
    const auto family = type.ok() ? akai_sample_family(type.value()) : std::nullopt;
    if (!family) {
        return nullptr;
    }
    std::vector<u8> data(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, data);
    if (!n.ok()) {
        return nullptr;
    }
    data.resize(n.value());
    auto sample = formats::open_akai_sample(std::move(data), *family);
    if (!sample.ok()) {
        return nullptr;
    }
    return std::make_unique<formats::AkaiSample>(std::move(sample.value()));
}

/// Reads a file with the size and the suffix of a voice.
std::unique_ptr<formats::SampleBank> open_cmi_bank(fs::Volume& volume, const fs::Entry& file) {
    constexpr std::string_view kSuffix = ".VC";
    if (file.folder || file.size != formats::kCmiVoiceBytes || !file.name.ends_with(kSuffix)) {
        return nullptr;
    }
    std::vector<u8> data(formats::kCmiVoiceBytes);
    auto n = volume.read(file, 0, data);
    if (!n.ok() || n.value() != data.size()) {
        return nullptr;
    }
    auto voice = formats::open_cmi_voice(data, file.name.substr(0, file.name.size() - kSuffix.size()));
    return voice.ok() ? std::make_unique<formats::CmiVoice>(std::move(voice.value())) : nullptr;
}

}  // namespace dc::fs_jobs::detail

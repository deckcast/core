// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/image_browse.hpp>

#include "browse_volumes.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/emu_e4.hpp>
#include <deckcast/fs/encrypted_disc.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/hfs.hpp>
#include <deckcast/fs/hfsplus.hpp>
#include <deckcast/fs/nintendo_disc.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/opera.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/qdos.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/track_volume.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/xdvdfs.hpp>
#include <deckcast/fs_jobs/disc_user_source.hpp>
#include <deckcast/fs_jobs/sample_bank_volume.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <system_error>
#include <tuple>
#include <utility>

namespace dc::fs_jobs {

namespace {

/// Gives the browser file system of a FAT type.
BrowseFileSystem fat_file_system(fs::FatType type) noexcept {
    switch (type) {
        case fs::FatType::fat12: return BrowseFileSystem::fat12;
        case fs::FatType::fat16: return BrowseFileSystem::fat16;
        case fs::FatType::fat32: return BrowseFileSystem::fat32;
    }
    return BrowseFileSystem::fat32;
}

/// Gives the label of an open volume, or an empty text for a file system without labels.
template <class V>
std::string label_of(const V& volume) {
    if constexpr (requires { volume.info().label; }) {
        return volume.info().label;
    } else if constexpr (requires { volume.label(); }) {
        return volume.label();
    } else {
        return {};
    }
}

/// Tells if a source has an HFS+ or HFSX volume header at byte 1024. A volume in a GPT or MBR partition is not at the
/// start: the browser lists the partitions for it.
bool hfsplus_at_start(fs::BlockSource& source) {
    std::array<u8, 2> signature{};
    if (source.block_count() * source.block_size() < 1536 || !source.read_bytes(1024, signature).ok()) {
        return false;
    }
    return signature[0] == 'H' && (signature[1] == '+' || signature[1] == 'X');
}

/// Finds the file system at the start of a partition from its boot sector and its HFS volume header: exFAT, NTFS, FAT,
/// HFS, HFS+ and HFSX. The flag tells if the browser opens it. Gives an empty name when no file system is known.
std::pair<std::string, bool> partition_file_system(fs::BlockSource& part) {
    std::array<u8, 1536> head{};
    const u64 size = part.block_count() * part.block_size();
    if (size < 512 || !part.read_bytes(0, std::span<u8>(head).first(size < head.size() ? 512 : head.size())).ok()) {
        return {"", false};
    }
    if (std::memcmp(head.data() + 3, "EXFAT   ", 8) == 0) {
        return {"exFAT", fs::open_exfat(part).ok()};
    }
    if (std::memcmp(head.data() + 3, "NTFS    ", 8) == 0) {
        return {"NTFS", fs::open_ntfs(part).ok()};
    }
    if (fs::has_fat(part)) {
        auto fat = fs::open_fat(part);
        if (fat.ok()) {
            return {fs::to_string(fat.value().info().type), true};
        }
    }
    if (size >= head.size()) {
        if (head[1024] == 'H' && (head[1025] == '+' || head[1025] == 'X')) {
            return {head[1025] == 'X' ? "HFSX" : "HFS+", fs::open_hfsplus(part).ok()};
        }
        if (head[1024] == 'B' && head[1025] == 'D') {
            // An HFS volume can wrap an HFS+ volume (TN1150 "HFS Wrapper").
            if (fs::has_hfsplus(part)) {
                return {"HFS+", fs::open_hfsplus(part).ok()};
            }
            return {"HFS", fs::has_hfs(part)};
        }
    }
    return {"", false};
}

/// Gives the entry of the list of file systems for a folder tree of an ISO 9660 volume.
BrowseVolume iso_volume_entry(const fs::IsoTree& tree) {
    BrowseVolume out;
    out.descriptor = tree.descriptor;
    switch (tree.kind) {
        case fs::IsoTreeKind::iso9660: break;
        case fs::IsoTreeKind::rock_ridge: out.file_system = BrowseFileSystem::rock_ridge; break;
        case fs::IsoTreeKind::joliet:
            out.file_system = BrowseFileSystem::joliet;
            out.detail = "level " + std::to_string(tree.joliet_level);
            break;
        case fs::IsoTreeKind::enhanced: out.file_system = BrowseFileSystem::iso1999; break;
        case fs::IsoTreeKind::supplementary: out.detail = "supplementary"; break;
    }
    return out;
}

/// Finds the file system of a game disc that starts at sector 0: XDVDFS, Opera, the file table of a GameCube disc, or
/// the partitions of a Wii or Wii U disc.
std::optional<BrowseFileSystem> game_file_system(fs::BlockSource& source) {
    if (source.block_size() != fs::kUserSectorBytes) {
        return std::nullopt;
    }
    if (fs::has_opera(source)) {
        return BrowseFileSystem::opera;
    }
    if (fs::has_wii_partitions(source)) {
        return BrowseFileSystem::wii;
    }
    if (fs::has_wii_u_disc(source)) {
        return BrowseFileSystem::wii_u;
    }
    if (fs::read_nintendo_header(source)) {
        return BrowseFileSystem::nintendo;
    }
    if (fs::find_xdvdfs(source)) {
        return BrowseFileSystem::xdvdfs;
    }
    return std::nullopt;
}

/// Tells if the name of a file says that it is a TAR archive in a compressed file, which the browser opens as an
/// archive and not as a compressed disc image.
bool compressed_tar_name(const std::filesystem::path& file) {
    std::string name = path_to_utf8(file.filename());
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    for (const std::string_view ext : {".tgz", ".tbz2", ".tbz", ".txz", ".tlz", ".tzst"}) {
        if (name.ends_with(ext)) {
            return true;
        }
    }
    return name.find(".tar.") != std::string::npos;
}

}  // namespace

/// Opens an archive when the file is no disc image, or when its name says that it is a compressed TAR. Else it opens
/// the image, and an archive when the image has no file system that the browser reads (for example a ZIP file of
/// documents, which core can also read as a compressed image).
Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                         const BrowseOptions& options) {
    if (auto floppy = ImageBrowser::open_floppy_browser(image, options);
        floppy.ok() || floppy.error().code != ErrorCode::not_found) {
        if (floppy.ok()) {
            floppy.value()->image_path_ = image;
        }
        return floppy;
    }
    const auto format = fs::detect_image_format(image);
    const bool archive = fs::looks_like_archive(image);
    if (archive && (format == fs::ImageFormat::unknown || compressed_tar_name(image))) {
        return ImageBrowser::open_archive_browser(image, options);
    }
    auto opened = ImageBrowser::open_disc_browser(image, format, options);
    if (!opened.ok() && archive && opened.error().code != ErrorCode::invalid_argument) {
        auto files = ImageBrowser::open_archive_browser(image, options);
        if (files.ok()) {
            return files;
        }
    }
    if (opened.ok()) {
        opened.value()->image_path_ = image;
    }
    return opened;
}

/// Opens the files of an archive and makes the list of each folder.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_archive_browser(const std::filesystem::path& file,
                                                                         const BrowseOptions& options) {
    fs::ArchiveOptions archive_options;
    archive_options.password = options.password;
    auto opened = fs::open_archive(file, archive_options);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& archive = *opened.value();
    const auto& entries = archive.entries();
    // A password that does not read the first encrypted file is wrong.
    if (!options.password.empty()) {
        for (usize i = 0; i < entries.size(); ++i) {
            if (entries[i].encrypted && !entries[i].folder && entries[i].size > 0) {
                std::array<u8, 1> probe{};
                if (auto n = archive.read(i, 0, probe); !n.ok()) {
                    return n.error();
                }
                break;
            }
        }
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    auto& info = browser->info_;
    info.format = fs::ImageFormat::unknown;
    info.file_system = BrowseFileSystem::archive;
    info.archive_format = fs::to_string(archive.info().format);
    for (const auto& f : archive.info().filters) {
        info.archive_format += " \xC2\xB7 " + f;
    }
    info.label = path_to_utf8(file.filename());
    info.track = 0;
    info.blocks = (archive.info().bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    info.needs_password = archive.info().encrypted && options.password.empty();
    browser->volume_ = detail::make_archive_volume(std::move(opened.value()));
    return browser;
}

/// Opens the image, finds the data session and its file system.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_disc_browser(const std::filesystem::path& image,
                                                                      fs::ImageFormat format,
                                                                      const BrowseOptions& options) {
    auto disc = fs::open_disc_image(image, {options.password});
    if (!disc.ok()) {
        // Logical evidence (L01, Lx01) has files and no sectors: core gives no disc image for it.
        if (format == fs::ImageFormat::ewf && disc.error().code == ErrorCode::unsupported) {
            return ImageBrowser::open_logical_browser(image);
        }
        return disc.error();
    }
    const auto& layout = disc.value()->layout();

    // The session: the one asked for, or the last one with a data track.
    std::optional<usize> track;
    int session = 0;
    for (const auto& s : layout.sessions) {
        if (options.session && s.number != *options.session) {
            continue;
        }
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            if (layout.tracks[i].session == s.number && layout.tracks[i].mode != fs::TrackMode::audio) {
                track = i;
                session = s.number;
                break;
            }
        }
    }
    if (!track) {
        // The program of a Jaguar disc is in audio tracks.
        if (auto console = fs::identify_audio_disc(*disc.value()); console.known() && !options.session) {
            std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
            browser->info_.format = format;
            browser->info_.sessions = static_cast<int>(layout.sessions.size());
            browser->info_.estimated = layout.estimated;
            browser->info_.blocks = static_cast<u64>(std::max(layout.end(), 0));
            browser->image_ = std::move(disc.value());
            browser->open_track_volume(std::move(console));
            return browser;
        }
        return fail(ErrorCode::not_found, options.session
                                              ? "Session " + std::to_string(*options.session) + " has no data track"
                                              : std::string("The image has no data track"));
    }
    const auto& t = layout.tracks[*track];

    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    for (const auto& s : layout.sessions) {
        for (const auto& x : layout.tracks) {
            if (x.session == s.number && x.mode != fs::TrackMode::audio) {
                browser->session_starts_.push_back(static_cast<u64>(std::max(x.start, 0)));
                break;
            }
        }
    }
    browser->info_.format = format;
    browser->info_.session = session;
    browser->info_.sessions = static_cast<int>(layout.sessions.size());
    browser->info_.track = t.number;
    browser->info_.estimated = layout.estimated;

    // A plain file of 2048-byte sectors reads directly; another container reads through its raw sectors.
    if (format == fs::ImageFormat::iso || format == fs::ImageFormat::toast || format == fs::ImageFormat::cdr) {
        auto file = fs::FileSource::open(image, fs::kUserSectorBytes);
        if (!file.ok()) {
            return file.error();
        }
        browser->source_ = std::move(file.value());
        // The bytes of the file are the bytes of the disk: a hard disk image (.img, .dd) can be written in place.
        browser->plain_disk_ = true;
    } else {
        // The files of a Dreamcast disc can be in a later data track of the session, after audio tracks.
        s32 end = t.end;
        for (const auto& x : layout.tracks) {
            if (x.session == session && x.mode != fs::TrackMode::audio) {
                end = std::max(end, x.end);
            }
        }
        browser->source_ = std::make_unique<DiscUserSource>(*disc.value(), static_cast<u64>(end));
    }
    browser->image_ = std::move(disc.value());
    if (auto opened = browser->open_data_track(static_cast<u64>(t.start), options); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Makes the volume of the tracks and keeps the facts of the disc.
void ImageBrowser::open_track_volume(fs::ConsoleDiscInfo disc) {
    volume_ = std::make_unique<fs::TrackVolume>(*image_, disc);
    info_.file_system = BrowseFileSystem::tracks;
    info_.label = disc.title;
    info_.console = std::move(disc);
}

/// Opens the volume first, because the detectors read files of it. The files of a CD-ROM XA disc that need raw sectors
/// get them from the image. A PlayStation 3 disc gets a source that decrypts before a file system opens.
Result<void> ImageBrowser::open_data_track(u64 start, const BrowseOptions& options) {
    if (start == 0 && source_->block_size() == fs::kUserSectorBytes) {
        info_.needs_keys = fs::open_ps3_disc(source_, options.keys) == fs::Ps3Disc::locked;
    }
    auto opened = open_volume(start, options);
    // A disk without a disc file system has no file of a console. A search in its folders would open its sample banks.
    const bool disc_volume = opened.ok() && !info_.volumes.empty();
    auto console = fs::identify_console_disc(*source_, start, disc_volume ? volume_.get() : nullptr);
    if (!opened.ok()) {
        if (console.tracks_only() && image_ != nullptr) {
            open_track_volume(std::move(console));
            return {};
        }
        return opened;
    }
    /// Tells if a track has Mode 2 sectors, the sectors of CD-ROM XA.
    const auto mode2 = [](const fs::ImageTrack& t) { return t.mode == fs::TrackMode::mode2; };
    if (image_ != nullptr && std::any_of(image_->layout().tracks.begin(), image_->layout().tracks.end(), mode2)) {
        volume_ = detail::make_raw_file_volume(std::move(volume_), *image_);
    }
    info_.console = std::move(console);
    if (info_.label.empty()) {
        info_.label = info_.console.title;
    }
    return {};
}

/// Opens the files of logical evidence. The evidence has one "session" and no data track.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_logical_browser(const std::filesystem::path& image) {
    auto evidence = fs::LogicalEvidence::open(image);
    if (!evidence.ok()) {
        return evidence.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    auto& info = browser->info_;
    const auto& ewf = evidence.value()->image().info();
    info.format = fs::ImageFormat::ewf;
    info.file_system = BrowseFileSystem::logical;
    info.label = !ewf.info.description.empty() ? ewf.info.description : ewf.info.evidence_number;
    info.track = 0;
    info.blocks = (ewf.media_bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->volume_ = std::move(evidence.value());
    return browser;
}

/// Opens the HFS+ volume of the source (also inside an HFS wrapper or a partition), else the HFS volume.
Result<void> ImageBrowser::open_hfs_volume() {
    if (fs::has_hfsplus(*source_)) {
        auto plus = fs::open_hfsplus(*source_);
        if (!plus.ok()) {
            return plus.error();
        }
        info_.file_system = BrowseFileSystem::hfsplus;
        info_.label = plus.value().info().label;
        info_.blocks = source_->block_count();
        volume_ = detail::own(std::move(plus.value()));
        return {};
    }
    auto hfs = fs::open_hfs(*source_);
    if (!hfs.ok()) {
        return hfs.error();
    }
    info_.file_system = BrowseFileSystem::hfs;
    info_.label = hfs.value().info().label;
    info_.blocks = source_->block_count();
    volume_ = detail::own(std::move(hfs.value()));
    return {};
}

/// Lists the file systems of the track: each folder tree of the ISO 9660 volume of the session, then UDF, HFS and the
/// file system of a game disc when the track starts at sector 0. Then it opens the one of the options. Without one, HFS
/// comes first when the options prefer it, then the game disc, then UDF, then the ISO 9660 tree with the most complete
/// names, then HFS.
Result<void> ImageBrowser::open_volume(u64 start, const BrowseOptions& options) {
    auto& source = *source_;
    // UDF and HFS are at the start of the disc. ISO 9660 of a later session starts at its first data track.
    const bool udf_here = start == 0 && fs::has_udf(source);
    fs::IsoOptions iso_options;
    iso_options.session_start = start;
    const auto iso = fs::open_iso9660(source, iso_options);
    // HFS+ in a partition of a hybrid disc counts here too. Without ISO 9660, open_disk_volume() lists the partitions.
    const bool hfs_here = start == 0 && (fs::has_hfs(source) || hfsplus_at_start(source) ||
                                         ((iso.ok() || udf_here) && fs::has_hfsplus(source)));
    const auto game = start == 0 ? game_file_system(source) : std::nullopt;
    info_.has_iso = iso.ok();
    info_.has_udf = udf_here;
    info_.has_hfs = hfs_here;
    if (!iso.ok() && !udf_here && !hfs_here && !game) {
        const Error why{ErrorCode::unsupported,
                        "Track " + std::to_string(info_.track) +
                            " has no file system that can be read here (ISO 9660, Joliet, Rock Ridge, "
                            "UDF, HFS, HFS+, FAT, NTFS or exFAT): " +
                            iso.error().message};
        // A hard disk image has a partition table or one FAT volume at its start, not a disc file system.
        return start == 0 ? open_disk_volume(options, why) : Result<void>(why);
    }

    /// Adds a file system to the list and gives its number.
    const auto add = [this](BrowseVolume volume) {
        volume.number = static_cast<int>(info_.volumes.size()) + 1;
        info_.volumes.push_back(std::move(volume));
        return info_.volumes.back().number;
    };
    // The numbers in the order in which the browser tries them.
    std::vector<int> order;
    if (iso.ok()) {
        for (const auto& tree : iso.value().info().trees) {
            add(iso_volume_entry(tree));
        }
        order.push_back(static_cast<int>(iso.value().info().tree) + 1);
    }
    if (udf_here) {
        const int number = add({0, BrowseFileSystem::udf, {}, 0});
        order.insert(options.prefer_iso ? order.end() : order.begin(), number);
    }
    if (game) {
        // The other file systems of an Xbox disc have only a video that asks for an Xbox.
        order.insert(order.begin(), add({0, *game, {}, 0}));
    }
    if (hfs_here) {
        const int number = add({0, fs::has_hfsplus(source) ? BrowseFileSystem::hfsplus : BrowseFileSystem::hfs, {}, 0});
        order.insert(options.prefer_hfs ? order.begin() : order.end(), number);
    }
    if (options.volume) {
        if (*options.volume < 1 || *options.volume > static_cast<int>(info_.volumes.size())) {
            return fail(ErrorCode::not_found, "The disc has no file system " + std::to_string(*options.volume));
        }
        order = {*options.volume};
    }
    // A damaged file system does not hide the others. The error is the one of the first choice.
    std::optional<Error> first_error;
    for (const int number : order) {
        auto opened = open_listed_volume(start, options, info_.volumes[static_cast<usize>(number) - 1]);
        if (opened.ok()) {
            info_.volume = number;
            return {};
        }
        if (!first_error) {
            first_error = opened.error();
        }
    }
    return *first_error;
}

/// Opens the file system of a game disc, UDF, HFS or HFS+, or the folder tree of an ISO 9660 volume. The ISO 9660 trees
/// are at the start of the list, in the order of the reader.
Result<void> ImageBrowser::open_listed_volume(u64 start, const BrowseOptions& options, const BrowseVolume& volume) {
    auto& source = *source_;
    /// Keeps the open volume of a game disc. A volume that did not open gives its error.
    const auto keep_game = [&](auto&& opened) -> Result<void> {
        if (!opened.ok()) {
            return opened.error();
        }
        info_.file_system = volume.file_system;
        info_.label = label_of(opened.value());
        info_.blocks = source.block_count();
        volume_ = detail::own(std::move(opened.value()));
        return {};
    };
    /// Keeps the partitions of an encrypted disc. A disc without a key that fits opens as an empty folder.
    const auto keep_partitions = [&](Result<std::unique_ptr<fs::PartitionedVolume>> opened) -> Result<void> {
        if (!opened.ok()) {
            return opened.error();
        }
        info_.file_system = volume.file_system;
        info_.blocks = source.block_count();
        info_.needs_keys = opened.value()->locked() > 0;
        volume_ = std::move(opened).value();
        return {};
    };
    switch (volume.file_system) {
        case BrowseFileSystem::opera: return keep_game(fs::open_opera(source));
        case BrowseFileSystem::xdvdfs: return keep_game(fs::open_xdvdfs(source));
        case BrowseFileSystem::wii: return keep_partitions(fs::open_wii_disc(source, options.keys));
        case BrowseFileSystem::wii_u: return keep_partitions(fs::open_wii_u_disc(source, options.keys));
        case BrowseFileSystem::nintendo: return keep_game(fs::open_nintendo_disc(source));
        default: break;
    }
    if (volume.file_system == BrowseFileSystem::hfs || volume.file_system == BrowseFileSystem::hfsplus) {
        return open_hfs_volume();
    }
    if (volume.file_system == BrowseFileSystem::udf) {
        auto udf = fs::open_udf(source);
        if (!udf.ok()) {
            return udf.error();
        }
        info_.label = udf.value().info().label;
        info_.blocks = source.block_count();
        volume_ = detail::own(std::move(udf.value()));
    } else {
        fs::IsoOptions iso_options;
        iso_options.session_start = start;
        iso_options.tree = static_cast<usize>(volume.number) - 1;
        auto iso = fs::open_iso9660(source, iso_options);
        if (!iso.ok()) {
            return iso.error();
        }
        info_.label = iso.value().info().label;
        info_.blocks = iso.value().info().block_count;
        volume_ = detail::own(std::move(iso.value()));
    }
    info_.file_system = volume.file_system;
    return {};
}

/// Reads the partition table. With no table, opens FAT, NTFS, exFAT, an Ensoniq disk or an E-mu E4 volume on the whole
/// source (a floppy disk, a "superfloppy" or the image of one volume). With a table, lists the partitions and opens the
/// partition of the options, or the first one that the browser reads.
Result<void> ImageBrowser::open_disk_volume(const BrowseOptions& options, const Error& why) {
    auto table = fs::read_partitions(*source_);
    if (!table.ok() || table.value().scheme == fs::PartitionScheme::none) {
        if (fs::has_fat(*source_) || fs::has_ntfs(*source_) || fs::has_exfat(*source_) || fs::has_ensoniq(*source_) ||
            fs::has_emu_e4(*source_) || fs::has_akai(*source_) || fs::has_qdos(*source_) || fs::has_amiga(*source_) ||
            fs::has_adfs(*source_) || fs::detect_cpm_format(*source_).ok()) {
            return open_part_volume(nullptr);
        }
        return why;
    }
    info_.partition_scheme = fs::to_string(table.value().scheme);
    for (const auto& p : table.value().partitions) {
        BrowsePartition bp;
        bp.number = static_cast<int>(p.number);
        bp.offset = p.offset;
        bp.bytes = p.bytes;
        bp.type = p.type;
        bp.name = p.name;
        auto part = fs::partition_source(*source_, p);
        std::tie(bp.file_system, bp.readable) = partition_file_system(*part);
        info_.partitions.push_back(std::move(bp));
    }
    const auto& parts = table.value().partitions;
    std::optional<usize> chosen;
    for (usize i = 0; i < parts.size(); ++i) {
        if (options.partition ? info_.partitions[i].number == *options.partition : info_.partitions[i].readable) {
            chosen = i;
            break;
        }
    }
    if (!chosen) {
        if (options.partition) {
            return fail(ErrorCode::not_found, "The disk has no partition " + std::to_string(*options.partition));
        }
        std::string found;
        for (const auto& p : info_.partitions) {
            found += (found.empty() ? "" : ", ") + std::to_string(p.number) + " " +
                     (p.file_system.empty() ? p.type : p.file_system);
        }
        return fail(
            ErrorCode::unsupported,
            "No partition of the " + info_.partition_scheme +
                " disk has a file system that can be read here (FAT, NTFS, exFAT, HFS or HFS+). The partitions: " +
                (found.empty() ? std::string("none") : found));
    }
    const auto& p = info_.partitions[*chosen];
    if (!p.readable) {
        return fail(ErrorCode::unsupported,
                    "Partition " + std::to_string(p.number) + " has " +
                        (p.file_system.empty() ? std::string("no known file system")
                                               : p.file_system + ", which cannot be opened here"));
    }
    info_.partition = p.number;
    return open_part_volume(fs::partition_source(*source_, parts[*chosen]));
}

namespace {

/// The most disk images next to an image that the browser opens to find a part of a split Ensoniq file.
constexpr usize kMaxPartImages = 256;

/// Gives the files in the folder of an image that have the extension of the image (any case) and are not larger than
/// max_bytes, without the image, sorted by name.
std::vector<std::filesystem::path> sibling_images(const std::filesystem::path& image, u64 max_bytes) {
    std::vector<std::filesystem::path> out;
    const std::string ext = lower_extension(image);
    std::error_code ec;
    for (std::filesystem::directory_iterator it(image.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        std::error_code type_ec;
        if (!it->is_regular_file(type_ec) || type_ec || lower_extension(path) != ext ||
            std::filesystem::equivalent(path, image, type_ec)) {
            continue;
        }
        const auto size = it->file_size(type_ec);
        if (type_ec || size > max_bytes) {
            continue;
        }
        out.push_back(path);
        if (out.size() >= kMaxPartImages) {
            break;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

/// Opens each disk image next to the image and looks in its Ensoniq volume for a file with the name, the type and the
/// multi-file index of the part.
std::optional<std::vector<u8>> ImageBrowser::read_ensoniq_part(const std::string& name, u8 type, u8 part) const {
    if (image_path_.empty()) {
        return std::nullopt;
    }
    for (const auto& path : sibling_images(image_path_, detail::kMaxInstrumentBytes * 4)) {
        auto other = open_image_browser(path);
        if (!other.ok()) {
            continue;
        }
        auto* folders = dynamic_cast<SampleFoldersVolume*>(other.value()->volume_.get());
        auto* ensoniq = folders != nullptr ? dynamic_cast<fs::EnsoniqVolume*>(&folders->inner()) : nullptr;
        if (ensoniq == nullptr) {
            continue;
        }
        std::optional<fs::Entry> found;
        /// Stops at the file with the name, the type and the multi-file index of the part.
        (void)ensoniq->walk([&](const std::string&, const fs::Entry& entry) {
            if (entry.folder || entry.name != name) {
                return true;
            }
            auto info = ensoniq->file_info(entry);
            if (info.ok() && info.value().type == type && info.value().number == part) {
                found = entry;
                return false;
            }
            return true;
        });
        if (!found || found->size > detail::kMaxInstrumentBytes) {
            continue;
        }
        std::vector<u8> data(static_cast<usize>(found->size));
        auto n = ensoniq->read(*found, 0, data);
        if (n.ok()) {
            data.resize(n.value());
            return data;
        }
    }
    return std::nullopt;
}

/// Keeps the partition source (or uses source_ when part is empty) and opens exFAT, NTFS, FAT, an Ensoniq disk, an
/// E-mu E4 volume, HFS+ or HFS on it, in this order.
Result<void> ImageBrowser::open_part_volume(std::unique_ptr<fs::BlockSource> part) {
    part_ = std::move(part);
    auto& source = part_ ? *part_ : *source_;
    const u64 bytes = source.block_count() * source.block_size();
    info_.blocks = (bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    info_.has_udf = false;
    info_.has_iso = false;
    info_.has_hfs = fs::has_hfs(source) || hfsplus_at_start(source);
    /// Keeps an open volume with its kind and its label. A volume that did not open gives its error.
    const auto keep = [this](auto&& opened, BrowseFileSystem kind) -> Result<void> {
        if (!opened.ok()) {
            return opened.error();
        }
        info_.file_system = kind;
        info_.label = label_of(opened.value());
        volume_ = detail::own(std::move(opened.value()));
        return {};
    };
    if (fs::has_exfat(source)) {
        return keep(fs::open_exfat(source), BrowseFileSystem::exfat);
    }
    if (fs::has_ntfs(source)) {
        return keep(fs::open_ntfs(source), BrowseFileSystem::ntfs);
    }
    if (fs::has_fat(source)) {
        auto fat = fs::open_fat(source);
        if (!fat.ok()) {
            return fat.error();
        }
        const auto kind = fat_file_system(fat.value().info().type);
        return keep(fat, kind);
    }
    if (fs::has_ensoniq(source)) {
        if (auto kept = keep(fs::open_ensoniq(source), BrowseFileSystem::ensoniq); !kept.ok()) {
            return kept;
        }
        // Each instrument file also shows as a folder of WAV files.
        /// Opens an instrument. An instrument that spans more than one disk gets its next parts from the disk images
        /// next to this image.
        auto opener = [this](fs::Volume& volume, const fs::Entry& file) {
            /// Reads a next part from a disk image next to this image.
            return detail::open_ensoniq_bank(volume, file, [this](const std::string& name, u8 type, u8 index) {
                return read_ensoniq_part(name, type, index);
            });
        };
        volume_ = std::make_unique<SampleFoldersVolume>(std::move(volume_), opener);
        return {};
    }
    if (fs::has_qdos(source)) {
        if (auto kept = keep(fs::open_qdos(source), BrowseFileSystem::qdos); !kept.ok()) {
            return kept;
        }
        // Each voice also shows as a WAV file.
        volume_ = std::make_unique<SampleFoldersVolume>(std::move(volume_), detail::open_cmi_bank,
                                                        SampleFoldersVolume::SingleSample::file);
        return {};
    }
    if (fs::has_akai(source)) {
        if (auto kept = keep(fs::open_akai(source), BrowseFileSystem::akai); !kept.ok()) {
            return kept;
        }
        // Each sample file also shows as a WAV file.
        volume_ = std::make_unique<SampleFoldersVolume>(std::move(volume_), detail::open_akai_bank,
                                                        SampleFoldersVolume::SingleSample::file);
        return {};
    }
    if (fs::has_emu_e4(source)) {
        return keep(fs::open_emu_e4(source), BrowseFileSystem::emu_e4);
    }
    if (fs::has_amiga(source)) {
        return keep(fs::open_amiga(source), BrowseFileSystem::amiga);
    }
    if (fs::has_adfs(source)) {
        return keep(fs::open_adfs(source), BrowseFileSystem::adfs);
    }
    if (auto format = fs::detect_cpm_format(source); format.ok() && !fs::has_hfsplus(source) && !fs::has_hfs(source)) {
        return keep(fs::open_cpm(source, *format.value()), BrowseFileSystem::cpm);
    }
    if (fs::has_hfsplus(source)) {
        return keep(fs::open_hfsplus(source), BrowseFileSystem::hfsplus);
    }
    return keep(fs::open_hfs(source), BrowseFileSystem::hfs);
}

/// Keeps the source and opens the volume of the track.
Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                          const BrowseTrack& track, const BrowseOptions& options) {
    if (!source || track.end <= track.start || track.end > source->block_count()) {
        return fail(ErrorCode::invalid_argument, "The track is outside the source");
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.session = track.session;
    browser->info_.sessions = track.sessions;
    browser->info_.track = track.track;
    browser->info_.disc = track.disc;
    browser->session_starts_ = track.session_starts;
    browser->source_ = std::move(source);
    if (auto opened = browser->open_data_track(track.start, options); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Keeps the disk and opens a partition of it, or the volume of the whole disk.
Result<std::unique_ptr<ImageBrowser>> open_disk_browser(std::unique_ptr<fs::BlockSource> disk,
                                                        const BrowseOptions& options) {
    if (!disk || disk->block_count() == 0) {
        return fail(ErrorCode::invalid_argument, "The drive has no medium");
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.removable = true;
    browser->plain_disk_ = true;
    browser->info_.blocks = disk->block_count();
    browser->session_starts_.push_back(0);
    browser->source_ = std::move(disk);
    const Error why{
        ErrorCode::unsupported,
        "The drive has no partition table and no file system that can be read here (FAT, NTFS, exFAT, HFS or "
        "HFS+)"};
    if (auto opened = browser->open_disk_volume(options, why); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

}  // namespace dc::fs_jobs

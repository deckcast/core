// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs_jobs/image_browse.hpp>

#include "browse_volumes.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/formats/cmi_voice.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/formats/sp12.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/d64.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/imd.hpp>
#include <deckcast/fs/kryoflux.hpp>
#include <deckcast/fs/msa.hpp>
#include <deckcast/fs/pc98.hpp>
#include <deckcast/fs/qdos.hpp>
#include <deckcast/fs/scp.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs_jobs/disc_user_source.hpp>
#include <deckcast/fs_jobs/sample_bank_volume.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <system_error>
#include <utility>

namespace dc::fs_jobs {

namespace {

/// Tells if a file is an ADF image: the name ends with ".adf" (any case), or the file has the size of an Amiga
/// floppy and starts with "DOS".
bool adf_file(const std::filesystem::path& file) {
    if (lower_extension(file) == ".adf") {
        return true;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || (size != fs::kAdfDoubleDensityBytes && size != fs::kAdfHighDensityBytes)) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::array<char, 3> mark{};
    return in.read(mark.data(), 3) && mark[0] == 'D' && mark[1] == 'O' && mark[2] == 'S';
}

/// Tells if the file has a size that an SP-12 dump can have: a D64 image of 35 tracks and up to the size of a D64 image
/// of 40 tracks with error bytes.
bool sp12_size(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    return !ec && size >= formats::kSp12DiskBytes && size <= 197376;
}

/// Tells if the file has the size of a D64 image (35 or 40 tracks, with or without error bytes). Some collections
/// name D64 images ".img".
bool d64_size(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    return !ec && (size == 174848 || size == 175531 || size == 196608 || size == 197376);
}

}  // namespace

/// Fills the facts that all floppy images share.
std::unique_ptr<ImageBrowser> ImageBrowser::make_floppy_browser(BrowseFileSystem file_system, std::string label,
                                                                u64 bytes) {
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    auto& info = browser->info_;
    info.format = fs::ImageFormat::unknown;
    info.file_system = file_system;
    info.label = std::move(label);
    info.session = 1;
    info.sessions = 1;
    info.track = 1;
    info.blocks = (bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    return browser;
}

/// Opens an HFE file, a KryoFlux dump (a trackCC.H.raw file and the other track files of its folder), an SCP file, a
/// PC-98 image, an ImageDisk file or an Atari ST MSA file through its decoded sectors (then FAT, Ensoniq and the other
/// disk file systems), a Fairlight CMI disk or voice,
/// a D64 file (named ".d64", or of the size of a D64 image with a D64 BAM) with 1-byte blocks, an Acorn ADFS image, an
/// Amiga ADF image, an Apple II image or a CP/M disk image.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_floppy_browser(const std::filesystem::path& image,
                                                                        const BrowseOptions& options) {
    const bool hfe = fs::is_hfe_file(image);
    const bool kryoflux = !hfe && fs::is_kryoflux_track_name(image);
    const bool scp = fs::is_scp_file(image);
    const bool pc98 = fs::is_pc98_image_file(image);
    const bool gkh = fs::is_gkh_file(image);
    const bool imd = fs::is_imd_file(image);
    if (hfe || kryoflux || scp || pc98 || gkh || imd || fs::is_msa_file(image)) {
        auto source = hfe        ? fs::open_hfe_source(image)
                      : kryoflux ? fs::open_kryoflux_source(image)
                      : scp      ? fs::open_scp_source(image)
                      : pc98     ? fs::open_pc98_source(image)
                      : gkh      ? fs::open_gkh_source(image)
                      : imd      ? fs::open_imd_source(image)
                                 : fs::open_msa_source(image);
        if (!source.ok()) {
            return source.error();
        }
        std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
        browser->info_.format = fs::ImageFormat::iso;
        browser->info_.session = 1;
        browser->info_.sessions = 1;
        browser->info_.track = 1;
        browser->info_.blocks = source.value()->block_count();
        browser->session_starts_.push_back(0);
        browser->source_ = std::move(source.value());
        const Error why{
            ErrorCode::unsupported,
            std::string("The floppy disk of the ") +
                (hfe        ? "HFE file"
                 : kryoflux ? "KryoFlux dump"
                 : scp      ? "SCP file"
                 : pc98     ? "PC-98 image"
                 : gkh      ? "GKH image"
                 : imd      ? "ImageDisk file"
                            : "MSA file") +
                " has no file system that can be read here (FAT, Amiga, CP/M, an Ensoniq disk or a Fairlight disk)"};
        if (auto opened = browser->open_disk_volume(options, why); !opened.ok()) {
            return opened.error();
        }
        return browser;
    }
    if (auto efe = open_efe_browser(image); efe.ok() || efe.error().code != ErrorCode::not_found) {
        return efe;
    }
    if (auto adfs = open_adfs_browser(image); adfs.ok() || adfs.error().code != ErrorCode::not_found) {
        return adfs;
    }
    if (adf_file(image)) {
        auto source = fs::FileSource::open(image, fs::kAmigaBlockBytes);
        if (!source.ok()) {
            return source.error();
        }
        auto volume = fs::open_amiga(*source.value());
        if (!volume.ok()) {
            return volume.error();
        }
        auto browser = make_floppy_browser(BrowseFileSystem::amiga, volume.value().info().label,
                                           volume.value().info().blocks * fs::kAmigaBlockBytes);
        browser->source_ = std::move(source.value());
        browser->volume_ = detail::own(std::move(volume.value()));
        return browser;
    }
    if (auto apple2 = open_apple2_browser(image); apple2.ok() || apple2.error().code != ErrorCode::not_found) {
        return apple2;
    }
    const bool named = lower_extension(image) == ".d64";
    if (!named && !d64_size(image) && sp12_size(image)) {
        // Some SP-12 dumps have a few sectors more than a D64 image.
        if (auto source = fs::FileSource::open(image, 1); source.ok()) {
            if (auto sp12 = open_sp12_browser(source.value()); sp12.ok() || sp12.error().code != ErrorCode::not_found) {
                return sp12;
            }
        }
    }
    if (named || d64_size(image)) {
        auto source = fs::FileSource::open(image, 1);
        if (!source.ok()) {
            return source.error();
        }
        // An SP-12 disk has no 1541 files: its sounds show as WAV files.
        if (auto sp12 = open_sp12_browser(source.value()); sp12.ok() || sp12.error().code != ErrorCode::not_found) {
            return sp12;
        }
        if (!fs::has_d64(*source.value())) {
            // A file with another name and the same size is left to the other readers.
            return named ? fail(ErrorCode::unsupported, "The file is not a Commodore 1541 disk image (D64)")
                         : fail(ErrorCode::not_found, "The file is not a Commodore 1541 disk image (D64)");
        }
        auto volume = fs::open_d64(*source.value());
        if (!volume.ok()) {
            return volume.error();
        }
        auto browser =
            make_floppy_browser(BrowseFileSystem::d64, volume.value().info().label, source.value()->block_count());
        browser->source_ = std::move(source.value());
        browser->volume_ = detail::own(std::move(volume.value()));
        return browser;
    }
    if (auto cmi = open_cmi_browser(image); cmi.ok() || cmi.error().code != ErrorCode::not_found) {
        return cmi;
    }
    if (auto cpm = open_cpm_browser(image); cpm.ok() || cpm.error().code != ErrorCode::not_found) {
        return cpm;
    }
    return fail(ErrorCode::not_found, "The file is not an HFE or D64 floppy image");
}

/// Opens an Apple II disk image: a .do, .po or .2mg file, or a file of 143360 or 819200 bytes (.dsk and others),
/// with a DOS 3.3 or ProDOS volume. It gives not_found for any other file, so that a PC disk named .dsk still opens.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_apple2_browser(const std::filesystem::path& image) {
    std::string ext = path_to_utf8(image.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const bool named = ext == ".do" || ext == ".po" || ext == ".2mg";
    if (ec || (!named && size != fs::kApple2DiskBytes && size != 819200)) {
        return fail(ErrorCode::not_found, "The file is not an Apple II disk image");
    }
    auto source = fs::FileSource::open(image, 1);
    if (!source.ok()) {
        return source.error();
    }
    if (!fs::has_apple2(*source.value())) {
        return named ? fail(ErrorCode::unsupported, "The file has no DOS 3.3 or ProDOS volume")
                     : fail(ErrorCode::not_found, "The file is not an Apple II disk image");
    }
    auto volume = fs::open_apple2(*source.value());
    if (!volume.ok()) {
        return volume.error();
    }
    auto browser = make_floppy_browser(BrowseFileSystem::apple2, volume.value().info().label, size);
    browser->source_ = std::move(source.value());
    browser->volume_ = detail::own(std::move(volume.value()));
    return browser;
}

/// Reads the whole image, opens the SP-12 table and shows the sounds through a SampleBankVolume.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_sp12_browser(std::unique_ptr<fs::FileSource>& source) {
    std::vector<u8> image(static_cast<usize>(source->block_count() * source->block_size()));
    if (image.size() < formats::kSp12DiskBytes || image.size() > (1U << 20)) {
        return fail(ErrorCode::not_found, "The file is not an E-mu SP-12 disk");
    }
    if (auto r = source->read_bytes(0, image); !r.ok()) {
        return r.error();
    }
    auto disk = formats::open_sp12_disk(image);
    if (!disk.ok() || disk.value().samples().empty()) {
        return fail(ErrorCode::not_found, "The file is not an E-mu SP-12 disk");
    }
    auto browser = make_floppy_browser(BrowseFileSystem::sp12, "SP-12", image.size());
    browser->source_ = std::move(source);
    browser->volume_ = std::make_unique<SampleBankVolume>(std::make_unique<formats::Sp12Disk>(std::move(disk.value())));
    return browser;
}

/// Reads the EFE header; an EFE file of an instrument shows its wavesamples through a SampleBankVolume.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_efe_browser(const std::filesystem::path& image) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    if (ec || size < formats::kEfeHeaderBytes || size > detail::kMaxInstrumentBytes + formats::kEfeHeaderBytes) {
        return fail(ErrorCode::not_found, "The file is not an EFE file");
    }
    std::ifstream in(image, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(image));
    }
    if (!formats::has_efe_header(bytes)) {
        return fail(ErrorCode::not_found, "The file is not an EFE file");
    }
    auto efe = formats::read_efe(bytes);
    if (!efe.ok()) {
        return efe.error();
    }
    if (efe.value().type != formats::kEnsoniqInstrumentType) {
        return fail(ErrorCode::unsupported, "The EFE file does not hold an Ensoniq instrument");
    }
    auto instrument = formats::open_ensoniq_instrument(std::move(efe.value().data));
    if (!instrument.ok()) {
        return instrument.error();
    }
    auto browser = make_floppy_browser(BrowseFileSystem::ensoniq, instrument.value().name(), size);
    browser->volume_ =
        std::make_unique<SampleBankVolume>(std::make_unique<formats::EnsoniqInstrument>(std::move(instrument.value())));
    return browser;
}

/// Opens an Acorn ADFS disk image: a .adf, .adl, .ads, .adm or .adx file, or a file of the size of an ADFS floppy,
/// with an ADFS map and root directory. It gives not_found for any other file, so that an Amiga ADF still opens.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_adfs_browser(const std::filesystem::path& image) {
    std::string ext = path_to_utf8(image.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const bool named = ext == ".adf" || ext == ".adl" || ext == ".ads" || ext == ".adm" || ext == ".adx";
    const bool sized = size == 163840 || size == 327680 || size == 655360 || size == 819200 || size == 1638400;
    if (ec || (!named && !sized)) {
        return fail(ErrorCode::not_found, "The file is not an ADFS disk image");
    }
    auto source = fs::FileSource::open(image, 1);
    if (!source.ok()) {
        return source.error();
    }
    if (!fs::has_adfs(*source.value())) {
        return fail(ErrorCode::not_found, "The file is not an ADFS disk image");
    }
    auto volume = fs::open_adfs(*source.value());
    if (!volume.ok()) {
        return volume.error();
    }
    auto browser = make_floppy_browser(BrowseFileSystem::adfs, volume.value().info().label, size);
    browser->source_ = std::move(source.value());
    browser->volume_ = detail::own(std::move(volume.value()));
    return browser;
}

/// Looks at the size first: a voice has 21888 bytes, and a disk 256256 or 512512.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_cmi_browser(const std::filesystem::path& image) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const bool voice = size == formats::kCmiVoiceBytes && lower_extension(image) == ".vc";
    if (ec || (!voice && size != fs::kQdosSingleSidedBytes && size != fs::kQdosDoubleSidedBytes)) {
        return fail(ErrorCode::not_found, "The file is not a Fairlight CMI disk or voice");
    }
    auto source = fs::FileSource::open(image, fs::kQdosSectorBytes);
    if (!source.ok()) {
        return source.error();
    }
    if (voice) {
        std::vector<u8> bytes(formats::kCmiVoiceBytes);
        if (auto r = source.value()->read_bytes(0, bytes); !r.ok()) {
            return r.error();
        }
        const std::string name = path_to_utf8(image.stem());
        auto opened = formats::open_cmi_voice(bytes, name);
        if (!opened.ok()) {
            return opened.error();
        }
        auto browser = make_floppy_browser(BrowseFileSystem::cmi_voice, name, size);
        browser->volume_ =
            std::make_unique<SampleBankVolume>(std::make_unique<formats::CmiVoice>(std::move(opened.value())));
        return browser;
    }
    if (!fs::has_qdos(*source.value())) {
        return fail(ErrorCode::not_found, "The file is not a Fairlight CMI disk");
    }
    auto browser = make_floppy_browser(BrowseFileSystem::qdos, {}, size);
    browser->source_ = std::move(source.value());
    if (auto opened = browser->open_part_volume(nullptr); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Opens a CP/M disk image: a file of the size of a CP/M format (see fs::cpm_formats()) with no FAT or Ensoniq file
/// system and a directory that fits the format. It gives not_found for any other file.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_cpm_browser(const std::filesystem::path& image) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const auto& formats = fs::cpm_formats();
    const auto sized = std::find_if(formats.begin(), formats.end(),
                                    /// Tells if the format has the size of the file.
                                    [size](const fs::CpmFormat& f) { return f.bytes() == size; });
    if (ec || sized == formats.end()) {
        return fail(ErrorCode::not_found, "The file does not have the size of a CP/M disk");
    }
    auto source = fs::FileSource::open(image, sized->sector_bytes);
    if (!source.ok()) {
        return source.error();
    }
    auto& src = *source.value();
    auto format = fs::detect_cpm_format(src);
    if (!format.ok() || fs::has_fat(src) || fs::has_ensoniq(src)) {
        return fail(ErrorCode::not_found, "The file is not a CP/M disk");
    }
    auto volume = fs::open_cpm(src, *format.value());
    if (!volume.ok()) {
        return volume.error();
    }
    auto browser = make_floppy_browser(BrowseFileSystem::cpm, volume.value().label(), size);
    browser->source_ = std::move(source.value());
    browser->volume_ = detail::own(std::move(volume.value()));
    return browser;
}

}  // namespace dc::fs_jobs

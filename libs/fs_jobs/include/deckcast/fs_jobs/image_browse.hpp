// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The image browser: opens the file system of a disc image of each container that core reads (ISO, BIN/CUE,
/// CloneCD, Alcohol, Nero, DiscJuggler, Toast, CDR, DMG and EnCase E01 and Ex01), lists its folders and extracts
/// files and folders. It reads UDF, ISO 9660, Joliet, Rock Ridge, HFS, HFS+, FAT, NTFS and exFAT, and the files of
/// EnCase logical evidence (L01, Lx01). It also opens archives (ZIP, 7z, RAR, TAR, CAB, LZH, XAR, compressed files,
/// MacBinary, BinHex, AppleSingle and AppleDouble): a Macintosh file with a resource fork shows a second, hidden file
/// "._name" in the AppleDouble format, as macOS writes on volumes that have no forks. On a disc with more than one
/// session it opens the last session that has a data track, because that session holds the files of the earlier
/// sessions too. When the session has more than one file system, BrowseInfo::volumes lists them and
/// BrowseOptions::volume selects one. On a hard disk image (for example an E01 or VHD of a disk) it reads the partition
/// table (MBR, GPT or Apple) and opens one partition. The browser never changes the image. Run the extract on a worker
/// thread. For a disc in a drive, give a source that reads the drive to open_source_browser().
///
/// The browser also opens the discs of game consoles: the file systems of 3DO, Xbox, Xbox 360 and GameCube discs, the
/// encrypted discs of Wii, Wii U and PlayStation 3 with the keys of the user, and the tracks of discs that have no file
/// system (PC Engine, PC-FX and Jaguar). BrowseInfo::console names the console and the game. On a CD-ROM XA disc, a
/// file with Form 2 or interleaved sectors (video and sound) reads as a RIFF file of raw sectors, as Windows copies it,
/// because its 2048-byte blocks alone lose data.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/disc_keys.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/volume.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {
class BlockSource;
}  // namespace dc::fs

namespace dc::fs_jobs {

/// The file systems that the browser reads.
enum class BrowseFileSystem {
    iso9660,     ///< ISO 9660 names (8.3 or level 2 and 3 names in upper case).
    joliet,      ///< The Joliet names (Unicode, up to 64 characters) of an ISO 9660 volume.
    rock_ridge,  ///< The Rock Ridge names, modes and symbolic links of an ISO 9660 volume.
    udf,         ///< UDF 1.02 to 2.60.
    hfs,         ///< HFS (Mac OS Standard), alone or on a hybrid Mac and PC disc.
    hfsplus,     ///< HFS+ or HFSX (Mac OS Extended), as on a Mac hard disk, a DMG or a Mac OS X disc.
    logical,     ///< The files and folders of EnCase logical evidence (L01, Lx01).
    fat12,       ///< FAT12, as on a floppy disk.
    fat16,       ///< FAT16.
    fat32,       ///< FAT32, as on a USB drive or a memory card.
    ntfs,        ///< NTFS, as on a Windows hard disk, with compressed and sparse files.
    exfat,       ///< exFAT, as on a large memory card or a USB drive.
    ensoniq,     ///< The disk of an Ensoniq EPS, EPS-16 Plus, ASR or VFX-SD sampler or keyboard.
    d64,         ///< A Commodore 1541 disk image (D64), as the E-mu SP-12 uses.
    emu_e4,      ///< The volume of an E-mu E4 sampler (EOS), as on an E-mu library CD-ROM.
    akai,        ///< The floppy of an Akai S900, S950, S1000, S1100, S2000, S2800, S3000 or S3200 sampler.
    cpm,         ///< A CP/M disk (IBM 8-inch, Amstrad CPC or PCW; see fs::cpm_formats()).
    amiga,       ///< An Amiga disk (OFS or FFS), as in an ADF image or a flux dump of an Amiga floppy.
    apple2,      ///< An Apple II disk (DOS 3.3 or ProDOS), as in a DSK, DO, PO or 2MG image.
    adfs,        ///< An Acorn ADFS disk (BBC Micro, Archimedes, RISC OS), as in an ADF or ADL image.
    qdos,        ///< The floppy of a Fairlight CMI Series I, II or IIx (QDOS).
    cmi_voice,   ///< One voice file (.VC) of a Fairlight CMI, shown as a WAV file.
    sp12,        ///< The sounds of an E-mu SP-12 disk (a D64 image), shown as WAV files.
    archive,     ///< The files of an archive (ZIP, 7z, RAR, TAR, MacBinary, BinHex and more; see fs::open_archive()).
    iso1999,     ///< The long names of an ISO 9660:1999 volume (the enhanced volume descriptor).
    opera,       ///< The Opera file system of a 3DO disc.
    xdvdfs,      ///< XDVDFS, as on the game partition of an Xbox or Xbox 360 disc.
    nintendo,    ///< The file table of a GameCube disc.
    wii,         ///< The partitions of a Wii disc as folders (fs::open_wii_disc()).
    wii_u,       ///< The partitions of a Wii U disc as folders (fs::open_wii_u_disc()).
    tracks,      ///< The tracks as files, for a console whose discs have no file system (fs::TrackVolume).
};

/// Gives the name of a file system, for example "Rock Ridge".
[[nodiscard]] const char* to_string(BrowseFileSystem file_system) noexcept;

/// The options of open_image_browser().
struct BrowseOptions {
    std::optional<int> session;  ///< The session to open (1 for the first). Empty opens the last data session.
    bool prefer_iso{false};      ///< Open ISO 9660 (with Joliet or Rock Ridge) when the volume also has UDF.
    bool prefer_hfs{false};      ///< Open HFS or HFS+ when the volume also has ISO 9660 or UDF (a hybrid disc).
    std::string password;        ///< The password of an encrypted image (DMG). Empty for other images.
    /// The partition to open on a hard disk image (BrowsePartition::number). Empty opens the first partition with a
    /// file system that the browser reads.
    std::optional<int> partition;
    /// The file system to open on a disc that has more than one (BrowseVolume::number). It goes before prefer_iso and
    /// prefer_hfs. Empty opens the file system with the most complete names.
    std::optional<int> volume;
    /// The keys of the user for a Wii, Wii U or PlayStation 3 disc, from fs::read_disc_keys(). The browser tries each
    /// key, and does not write a key to a file or a message.
    std::vector<fs::DiscKey> keys;
};

/// One file system of a disc. A disc can have more than one, for example ISO 9660, Joliet and UDF. They usually show
/// the same files with other names, and point to the same sectors.
struct BrowseVolume {
    int number{0};                                            ///< The number of the file system (1 for the first).
    BrowseFileSystem file_system{BrowseFileSystem::iso9660};  ///< The kind of the file system.
    std::string detail;  ///< What tells it from a file system of the same kind, for example "level 3", or empty.
    u64 descriptor{0};   ///< The sector of its ISO 9660 volume descriptor, or 0 for UDF and HFS.
};

/// Gives the text of a file system for a list, for example "Joliet, level 3, descriptor in sector 17".
[[nodiscard]] std::string describe_volume(const BrowseVolume& volume);

/// One partition of a hard disk image.
struct BrowsePartition {
    int number{0};            ///< The number of the partition (1 for the first). Logical MBR partitions start at 5.
    u64 offset{0};            ///< The first byte of the partition in the disk.
    u64 bytes{0};             ///< The size of the partition in bytes.
    std::string type;         ///< The type of the partition table, for example "FAT32 (LBA)" or "EFI system".
    std::string name;         ///< The name in the partition table (GPT and Apple), or empty.
    std::string file_system;  ///< The file system that the browser found, for example "FAT32" or "NTFS", or empty.
    bool readable{false};     ///< The browser can open the file system of the partition.
};

/// The facts of an open file system.
struct BrowseInfo {
    fs::ImageFormat format{fs::ImageFormat::unknown};         ///< The container of the image.
    BrowseFileSystem file_system{BrowseFileSystem::iso9660};  ///< The file system that the browser reads.
    std::string label;                                        ///< The volume label.
    int session{1};                                           ///< The session of the file system.
    int sessions{1};                                          ///< The sessions of the image.
    int track{1};                                             ///< The data track of the file system.
    u64 blocks{0};                                            ///< The size of the volume in 2048-byte blocks.
    bool has_udf{false};                                      ///< The volume has UDF.
    bool has_iso{false};                                      ///< The volume has ISO 9660.
    bool has_hfs{false};                                      ///< The volume has HFS or HFS+.
    bool disc{false};                         ///< The file system is on a disc in a drive, not in an image file.
    bool removable{false};                    ///< The file system is on a USB drive or a memory card.
    std::string partition_scheme;             ///< "MBR", "GPT" or "Apple partition map" on a hard disk, else empty.
    int partition{0};                         ///< The open partition (BrowsePartition::number), or 0 for none.
    std::vector<BrowsePartition> partitions;  ///< The partitions of a hard disk image, in the order of the table.
    /// The track layout was made from the sectors of a container whose descriptor dc_fs does not read
    /// (fs::DiscLayout::estimated).
    bool estimated{false};
    /// The format of an archive (BrowseFileSystem::archive) with its compression, for example "TAR · gzip", or empty.
    std::string archive_format;
    /// The archive has encrypted files and the browser has no password: it lists the files, but their reads fail.
    bool needs_password{false};
    /// The disc of a console has encrypted parts that no key of BrowseOptions::keys opens. A Wii or Wii U disc then
    /// shows only the partitions that opened. A PlayStation 3 disc lists its files, but the reads of the encrypted
    /// files fail.
    bool needs_keys{false};
    /// The file systems of the data track of a disc. Empty on a hard disk, a floppy or an archive.
    std::vector<BrowseVolume> volumes;
    int volume{0};  ///< The open file system (BrowseVolume::number), or 0 when volumes is empty.
    /// The game console that the disc is for, with the title and the product number. See fs::identify_console_disc().
    fs::ConsoleDiscInfo console;
};

/// The data track to open with open_source_browser(). The sector numbers are absolute (LBA).
struct BrowseTrack {
    int session{1};    ///< The session of the track.
    int sessions{1};   ///< The sessions of the disc.
    int track{1};      ///< The number of the track.
    u64 start{0};      ///< The first sector of the track.
    u64 end{0};        ///< The sector after the last sector that the volume can use.
    bool disc{false};  ///< The source is a disc in a drive (BrowseInfo::disc).
    /// The first data sector of each session from the TOC, for ImageBrowser::find_recoverable(). It can be empty.
    std::vector<u64> session_starts;
};

/// One entry of a folder.
struct BrowseEntry {
    std::string name;       ///< The name in UTF-8.
    bool folder{false};     ///< True for a folder.
    bool hidden{false};     ///< The writer asked to hide the entry.
    u64 size{0};            ///< The size in bytes of a file.
    fs::DateTime modified;  ///< The modification date, when the file system has it.
    std::string link;       ///< The target of a symbolic link (Rock Ridge), or empty.
    u32 mode{0};            ///< The POSIX mode (Rock Ridge), or 0.
};

/// The result of an extract.
struct ExtractReport {
    u64 files{0};                     ///< The files written.
    u64 folders{0};                   ///< The folders made.
    u64 links{0};                     ///< The symbolic links written as small text files (see extract()).
    u64 bytes{0};                     ///< The bytes of the files written.
    std::vector<std::string> failed;  ///< The paths that could not be read or written, with the reason.
};

/// What ImageBrowser::find_recoverable() searches (docs/specs/disc-storage.md in core, section 6).
struct RecoverScan {
    bool deleted{true};   ///< The deleted files and folders of a FAT, exFAT or NTFS volume.
    bool sessions{true};  ///< The files of the earlier sessions of a disc that the last session deleted or replaced.
    bool lost{false};     ///< The files in the free space of a FAT, exFAT or NTFS volume, found by their headers.
    /// For the sessions: also search each sector for volume descriptors, for a damaged TOC or a session at another
    /// gap. It reads all of the disc.
    bool full_scan{false};
};

/// One file or folder that ImageBrowser::find_recoverable() found.
struct RecoveredEntry {
    std::string path;                                    ///< The path, for example "/DOCS/REPORT.TXT".
    bool folder{false};                                  ///< True for a folder.
    u64 size{0};                                         ///< The size in bytes of a file.
    fs::DateTime modified;                               ///< The modification date, when the record has it.
    fs::RecoveredKind kind{fs::RecoveredKind::deleted};  ///< Deleted, lost, or of an earlier session.
    fs::Confidence confidence{fs::Confidence::low};      ///< How sure the scan is about the data.
    bool name_guessed{false};                            ///< A part of the name is not known; "_" stands for it.
    int session{0};                                      ///< The session of a file of an earlier session, else 0.
    bool replaced{false};                                ///< A later session has another file with this path.
    u64 offset{0};                                       ///< The byte of the source where the data starts.
};

/// The result of ImageBrowser::find_recoverable().
struct RecoverReport {
    std::vector<RecoveredEntry> entries;  ///< The files and folders, by kind, then in the order of the scans.
    int sessions{0};                      ///< The ISO 9660 sessions that the session scan found.
    /// The scans that could not run on this volume, with the reason, for example "Lost files: HFS+ is not searched".
    std::vector<std::string> skipped;
};

/// The progress of an extract: the bytes done, the bytes of all files, and the path of the current file.
using ExtractProgress = std::function<void(u64 done, u64 total, const std::string& path)>;

/// An open file system of a disc image. It keeps the image open. Use one browser from one thread at a time.
class ImageBrowser {
public:
    /// Closes the image.
    ~ImageBrowser();
    ImageBrowser(const ImageBrowser&) = delete;
    ImageBrowser& operator=(const ImageBrowser&) = delete;

    /// Gives the facts of the file system.
    [[nodiscard]] const BrowseInfo& info() const noexcept { return info_; }

    /// Lists a folder from its path, for example "/" or "/PHOTOS/2026". Folders come first, then files, each by
    /// name. The list has no "." and ".." entries.
    [[nodiscard]] Result<std::vector<BrowseEntry>> list(std::string_view path);

    /// Gives the entry of a path. "/" gives the root folder.
    [[nodiscard]] Result<BrowseEntry> stat(std::string_view path);

    /// Writes a file or a folder (with all that it holds) into the folder to. The folder is made when it does not
    /// exist. A file that exists is replaced. A symbolic link becomes a small file that holds its target, because
    /// not each system can make links. An entry that fails goes into the report, and the extract goes on; a write
    /// error of the destination stops it. A cancel stops it with ErrorCode::conflict.
    [[nodiscard]] Result<ExtractReport> extract(std::string_view path, const std::filesystem::path& to,
                                                const ExtractProgress& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number
    /// of bytes read.
    [[nodiscard]] Result<usize> read(std::string_view path, u64 offset, std::span<u8> out);

    /// Runs the forensic scans of the options on the volume, on the worker thread. The scans read only. The result
    /// stays in the browser for extract_recovered(); a new scan replaces it. Deleted and lost files need FAT, exFAT
    /// or NTFS; earlier sessions need ISO 9660 on a disc. A cancel stops between the scans with ErrorCode::conflict.
    [[nodiscard]] Result<RecoverReport> find_recoverable(const RecoverScan& scan,
                                                         const std::atomic<bool>* cancel = nullptr);

    /// Writes recovered files (indexes into the entries of the last find_recoverable()) into the folder to, with
    /// their paths. A file of an earlier session goes into "Session N", a lost file into "Lost files", and a deleted
    /// file into "Deleted files". A folder writes no files: select its files. Names that exist get " (2)" and more.
    [[nodiscard]] Result<ExtractReport> extract_recovered(const std::vector<usize>& indexes,
                                                          const std::filesystem::path& to,
                                                          const ExtractProgress& progress = {},
                                                          const std::atomic<bool>* cancel = nullptr);

    /// Reads bytes of a recovered file (an index into the entries of the last find_recoverable()) from a byte offset.
    [[nodiscard]] Result<usize> read_recovered(usize index, u64 offset, std::span<u8> out);

    /// Tells if a secure erase can write the open volume: FAT, exFAT or NTFS on a whole
    /// disk (a USB drive or a memory card) or in a plain disk image file (.img, .dd).
    [[nodiscard]] bool can_erase() const noexcept;
    /// Gives the byte offset of the open volume on its disk: the start of its partition, or 0.
    [[nodiscard]] u64 volume_offset() const noexcept;
    /// Gives the size of the open volume in bytes: the size of its partition, or the size of the disk.
    [[nodiscard]] u64 volume_bytes() const noexcept;
    /// Tells if the volume writer can change the files of the open volume. The
    /// conditions are the same as for can_erase().
    [[nodiscard]] bool can_write() const noexcept { return can_erase(); }
    /// Plans the secure erase of files and folders of the open volume (dc::fs::Volume::erase_plan()), at byte offsets
    /// of the whole disk. It fails with unsupported when can_erase() is false.
    [[nodiscard]] Result<fs::ErasePlan> plan_erase(const std::vector<std::string>& paths);
    /// Plans to write over the data of deleted and lost files of the last find_recoverable() (indexes into its
    /// entries), at byte offsets of the whole disk. Only the clusters that are free now are in the plan; a file whose
    /// clusters other files use again, or whose data is in its record, is in ErasePlan::kept.
    [[nodiscard]] Result<fs::ErasePlan> plan_recovered_erase(const std::vector<usize>& indexes);
    /// Plans to write over all free clusters of the open volume, at byte offsets of the whole disk.
    [[nodiscard]] Result<fs::ErasePlan> plan_free_space_erase();

private:
    /// Lets open_image_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                                    const BrowseOptions& options);
    /// Lets open_source_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                                     const BrowseTrack& track,
                                                                     const BrowseOptions& options);
    /// Lets open_disk_browser() fill the browser.
    friend Result<std::unique_ptr<ImageBrowser>> open_disk_browser(std::unique_ptr<fs::BlockSource> disk,
                                                                   const BrowseOptions& options);
    /// Makes an empty browser; the open functions fill it.
    ImageBrowser();

    /// Opens UDF, ISO 9660 or HFS on source_ for the data track that starts at sector start (absolute).
    [[nodiscard]] Result<void> open_volume(u64 start, const BrowseOptions& options);

    /// Shows the tracks of image_ as files, for a disc without a file system. disc has the facts of the disc.
    void open_track_volume(fs::ConsoleDiscInfo disc);

    /// Opens the disc file system of open_volume() and finds the console of the disc. A disc of a console without a
    /// file system opens as its tracks when the browser has an image.
    [[nodiscard]] Result<void> open_data_track(u64 start, const BrowseOptions& options);

    /// Opens a file system of info_.volumes on source_, for the data track that starts at sector start (absolute).
    [[nodiscard]] Result<void> open_listed_volume(u64 start, const BrowseOptions& options, const BrowseVolume& volume);

    /// Opens the files and folders of logical evidence (L01, Lx01). The browser has no source_ then.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_logical_browser(const std::filesystem::path& image);

    /// Opens the file system of a disc or disk image (format from fs::detect_image_format()).
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_disc_browser(const std::filesystem::path& image,
                                                                                 fs::ImageFormat format,
                                                                                 const BrowseOptions& options);

    /// Opens the files of an archive. The browser has no source_ then. A password that does not read the first
    /// encrypted file fails with invalid_argument.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_archive_browser(const std::filesystem::path& file,
                                                                                    const BrowseOptions& options);

    /// Opens a floppy disk image that is not a plain file of sectors: an HFE file, a KryoFlux dump, an SCP file, a
    /// PC-98 image (D88, FDI or HDM), an Atari ST MSA file, a GKH image or an ImageDisk file (decoded to their
    /// sectors), an Ensoniq EFE file, a Fairlight CMI disk or voice, a Commodore 1541 image (D64) or a CP/M disk image.
    /// It gives not_found when the file is none of these.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_floppy_browser(const std::filesystem::path& image,
                                                                                   const BrowseOptions& options);

    /// Opens an EFE file (the Giebler image of one Ensoniq file) of an instrument as a folder of WAV files. It gives
    /// not_found for a file without an EFE header and unsupported for an EFE file of another type.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_efe_browser(const std::filesystem::path& image);
    /// Opens the image of a Fairlight CMI disk, or a voice file (.vc) of a CMI as a folder with one WAV file. It gives
    /// not_found for any other file.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_cmi_browser(const std::filesystem::path& image);
    /// Makes the browser of a floppy image that holds one volume. The caller gives it its volume.
    [[nodiscard]] static std::unique_ptr<ImageBrowser> make_floppy_browser(BrowseFileSystem file_system,
                                                                           std::string label, u64 bytes);
    /// Opens a CP/M disk image (see open_floppy_browser()). It gives not_found when the file is not one.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_cpm_browser(const std::filesystem::path& image);
    /// Opens an Apple II disk image (DOS 3.3 or ProDOS). It gives not_found for a file that is not one.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_apple2_browser(const std::filesystem::path& image);
    /// Opens an Acorn ADFS disk image (old map or new map). It gives not_found for a file that is not one.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_adfs_browser(const std::filesystem::path& image);
    /// Opens the sounds of an E-mu SP-12 disk in a D64 image as a folder of WAV files. On success the browser takes the
    /// source. It gives not_found when the image is not an SP-12 disk.
    [[nodiscard]] static Result<std::unique_ptr<ImageBrowser>> open_sp12_browser(
        std::unique_ptr<fs::FileSource>& source);

    /// Opens the HFS+ volume of source_ (also inside an HFS wrapper or an Apple partition map), else the HFS volume.
    [[nodiscard]] Result<void> open_hfs_volume();

    /// Opens a partition of a hard disk on source_, or a FAT volume on all of source_ when it has no partition table.
    /// The volume on the disc failed with why.
    [[nodiscard]] Result<void> open_disk_volume(const BrowseOptions& options, const Error& why);

    /// Opens the exFAT, NTFS, FAT, HFS+ or HFS volume of a source that the browser keeps in part_.
    [[nodiscard]] Result<void> open_part_volume(std::unique_ptr<fs::BlockSource> part);

    /// Reads part `part` of a split Ensoniq file (the same name and type, with that multi-file index) from a disk image
    /// in the folder of this image, with the same extension. It gives nothing when no such image holds the part.
    [[nodiscard]] std::optional<std::vector<u8>> read_ensoniq_part(const std::string& name, u8 type, u8 part) const;

    /// Finds the entry of a path in the open volume.
    [[nodiscard]] Result<fs::Entry> find(std::string_view path);

    /// Lists a folder entry of the open volume.
    [[nodiscard]] Result<std::vector<fs::Entry>> list_entry(const fs::Entry& folder);

    /// Reads bytes of a file entry of the open volume.
    [[nodiscard]] Result<usize> read_entry(const fs::Entry& file, u64 offset, std::span<u8> out);

    BrowseInfo info_;
    std::unique_ptr<fs::DiscImage> image_;
    std::unique_ptr<fs::BlockSource> source_;
    std::unique_ptr<fs::BlockSource> part_;       // After source_: the open partition reads through source_.
    std::unique_ptr<fs::Volume> volume_;          // The open file system, of any kind (see fs::Volume).
    std::vector<u64> session_starts_;             // The first data sector of each session, from the TOC, for the scans.
    std::vector<fs::RecoveredFile> recovered_;    // The items of the last find_recoverable().
    fs::BlockSource* recovered_source_{nullptr};  // The source that the extents of recovered_ use.
    bool plain_disk_{false};  // source_ has the bytes of a whole disk or of a plain disk image file, from byte 0.
    std::filesystem::path image_path_;  // The image file that open_image_browser opened, or empty.
};

/// Opens the file system of a disc image. It fails with not_found when the image has no data track, and with
/// unsupported when the data track has no file system that the browser reads (for example APFS).
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                                       const BrowseOptions& options = {});

/// Opens the file system of a data track on a source of 2048-byte sectors, where block N is sector (LBA) N. The
/// browser keeps the source. The source can read a disc in a drive (BrowseTrack::disc).
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                                        const BrowseTrack& track,
                                                                        const BrowseOptions& options = {});

/// Opens the file system of a whole disk, for example a USB drive or a memory card through fs::RawDriveSource. It
/// reads the partition table (MBR, GPT or Apple) and opens the partition of the options, or the first partition with
/// a file system that the browser reads. A disk with no table is one volume ("superfloppy"). The browser keeps the
/// disk and sets BrowseInfo::removable. It fails with invalid_argument for an empty disk, with not_found for a
/// partition that the table does not have, and with unsupported when no partition has a file system that the
/// browser reads.
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_disk_browser(std::unique_ptr<fs::BlockSource> disk,
                                                                      const BrowseOptions& options = {});

/// Gives a name of an image that is safe as one part of a path on this system: "." and ".." and an empty name become
/// "_", and the characters "/", "\\", ":", "*", "?", "\"", "<", ">", "|" and the control characters become "_". An
/// image can hold such names (damaged or hostile images), and the extract must not write outside its folder.
[[nodiscard]] std::string safe_file_name(std::string_view name);

}  // namespace dc::fs_jobs

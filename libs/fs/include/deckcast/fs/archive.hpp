// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Archive files: lists the files of an archive and reads them.
///
/// The reader opens ZIP, 7z, RAR (versions 1.5 to 5), TAR, CPIO, CAB, LHA and LZH, XAR, AR (and DEB), RPM, WARC and
/// ISO 9660 through libarchive. It also opens one compressed file (gzip, bzip2, xz, lzma, lzip, compress (.Z), zstd and
/// LZ4), with or without TAR in it. It reads the formats of older Macintosh software itself: MacBinary I, II and III,
/// BinHex 4.0 (RFC 1741), AppleSingle and AppleDouble (RFC 1740), and StuffIt archives (1.5 to 4, and 5 and later,
/// also in a MacBinary or BinHex file). A Macintosh file has a data fork and a resource fork; read() gives each fork.
/// It also reads Compound File Binary files ([MS-CFB]): Windows Installer
/// packages (MSI, MSM, MSP) and Office 97 to 2003 documents, with a folder for each storage and a file for each stream,
/// SquashFS 4.0 images, Compiled HTML Help (CHM) files and ARJ archives.
/// A build without libarchive opens only the Macintosh formats, StuffIt archives, compound files, SquashFS images, CHM
/// files and ARJ archives.
///
/// The reader never changes the archive. Use one archive from one thread at a time.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The formats of archives.
enum class ArchiveFormat {
    unknown,      ///< Not an archive that the reader opens.
    zip,          ///< ZIP (PKWARE), with Deflate, bzip2, LZMA, XZ or zstd, and ZipCrypto or AES.
    seven_zip,    ///< 7z.
    rar,          ///< RAR 1.5 to 4.
    rar5,         ///< RAR 5.
    tar,          ///< TAR (POSIX, GNU and the old format).
    cpio,         ///< CPIO (binary, odc, newc and crc).
    cab,          ///< Microsoft Cabinet.
    lha,          ///< LHA and LZH.
    xar,          ///< XAR (Apple installer packages, .pkg and .xip).
    ar,           ///< AR (Unix libraries and Debian packages).
    iso9660,      ///< An ISO 9660 image, read as an archive.
    warc,         ///< WARC (web archives).
    compressed,   ///< One compressed file with no archive in it (for example a .gz of a text file).
    macbinary,    ///< MacBinary I, II or III.
    binhex,       ///< BinHex 4.0.
    applesingle,  ///< AppleSingle.
    appledouble,  ///< AppleDouble (the header file, often "._name").
    cfb,          ///< A Compound File Binary file ([MS-CFB]), for example an Office 97 to 2003 document.
    msi,          ///< A Windows Installer package (MSI, MSM, MSP): a compound file with packed stream names.
    stuffit,      ///< StuffIt 1.5 to 4 (the old format), also in a MacBinary or BinHex file.
    stuffit5,     ///< StuffIt 5 and later (the format that starts with "StuffIt (c)1997-").
    squashfs,     ///< A SquashFS 4.0 image (gzip, LZMA, LZO, xz, LZ4 or zstd), read as an archive.
    chm,          ///< Microsoft Compiled HTML Help (CHM, the ITSF format), uncompressed or LZX compressed.
    arj,          ///< ARJ (methods 0 to 4), also self-extracting.
};

/// Gives the name of a format, for example "7z".
[[nodiscard]] const char* to_string(ArchiveFormat format) noexcept;

/// A fork of a file. Files of the Macintosh formats have two forks; the other formats have only the data fork.
enum class ArchiveFork {
    data,      ///< The data fork: the contents of the file.
    resource,  ///< The resource fork of a Macintosh file.
};

/// One file or folder of an archive.
struct ArchiveEntry {
    std::string path;         ///< The path in UTF-8, with "/" between the parts and no "/" at the start or the end.
    bool folder{false};       ///< True for a folder.
    u64 size{0};              ///< The bytes of the data fork.
    u64 resource_size{0};     ///< The bytes of the resource fork, or 0.
    DateTime modified;        ///< The modification date, when the archive has it.
    u32 mode{0};              ///< The POSIX mode, or 0 when the archive has none.
    std::string link;         ///< The target of a symbolic link, or empty.
    bool encrypted{false};    ///< The data is encrypted: the read needs ArchiveOptions::password.
    std::string mac_type;     ///< The Finder file type (4 characters) of a Macintosh file, or empty.
    std::string mac_creator;  ///< The Finder creator (4 characters) of a Macintosh file, or empty.
    u16 finder_flags{0};      ///< The Finder flags of a Macintosh file, or 0.
};

/// The facts of an open archive.
struct ArchiveInfo {
    ArchiveFormat format{ArchiveFormat::unknown};  ///< The format of the archive.
    std::vector<std::string> filters;  ///< The compression around the archive, outer first, for example {"gzip"}.
    bool encrypted{false};             ///< One or more entries are encrypted (or the list of names is).
    u64 files{0};                      ///< The files (not folders) of the archive.
    u64 bytes{0};                      ///< The bytes of all data forks and resource forks.
};

/// The options of open_archive().
struct ArchiveOptions {
    std::string password;                  ///< The password of an encrypted archive, or empty.
    u64 max_entries{1'000'000};            ///< The most entries that the reader lists; more fails with parse.
    u64 max_memory_bytes{u64{512} << 20};  ///< The largest decoded BinHex file that the reader keeps in memory.
};

/// An open archive. It keeps the file open.
class Archive {
public:
    /// Closes the archive.
    virtual ~Archive() = default;

    /// Gives the facts of the archive.
    [[nodiscard]] const ArchiveInfo& info() const noexcept { return info_; }

    /// Gives all entries, in the order of the archive. The list has an entry for each folder, also for folders that
    /// the archive does not list but its files are in.
    [[nodiscard]] const std::vector<ArchiveEntry>& entries() const noexcept { return entries_; }

    /// Gives the index of the entry of a path ("a/b.txt", with or without a "/" at the start), or not_found.
    [[nodiscard]] Result<usize> find(std::string_view path) const;

    /// Reads bytes of a fork of a file from a byte offset. The read stops at the end of the fork; the result is the
    /// number of bytes read. A read after the previous read is fast; a read before it can start the decoding again
    /// from the start of the archive (solid archives). An encrypted file with no password or a wrong password fails
    /// with invalid_argument.
    [[nodiscard]] virtual Result<usize> read(usize index, u64 offset, std::span<u8> out,
                                             ArchiveFork fork = ArchiveFork::data) = 0;

protected:
    /// Makes an empty archive; the subclass fills info_ and entries_.
    Archive() = default;

    /// Adds the entries of the folders that the files are in but the archive does not list (at the end), removes
    /// repeated folder entries and fills the counts of info_. Call it after entries_ is filled. It gives, for each
    /// entry before the call, its index after the call (SIZE_MAX for a removed entry).
    std::vector<usize> finish_entries();

    ArchiveInfo info_;                   ///< The facts of the archive.
    std::vector<ArchiveEntry> entries_;  ///< The entries of the archive.
};

/// Opens an archive. It fails with parse when the file is not an archive that the reader opens, and with unsupported
/// when the format needs libarchive and the build does not have it.
[[nodiscard]] Result<std::unique_ptr<Archive>> open_archive(const std::filesystem::path& file,
                                                            const ArchiveOptions& options = {});

/// Tells from the first bytes whether a file is an archive that open_archive() opens. It does not open the archive,
/// and it reads at most 4 KiB.
[[nodiscard]] bool looks_like_archive(const std::filesystem::path& file);

/// Gives the file name extensions of archives, in lower case with the dot, for example ".7z" and ".tar.gz".
[[nodiscard]] const std::vector<std::string>& archive_extensions();

/// Cleans a path from an archive: makes "\" into "/", removes "/" at the start and the end, "." parts and empty
/// parts. A ".." part stays; the caller must not write outside its folder (see safe_file_name() of dc_fs_jobs).
[[nodiscard]] std::string clean_archive_path(std::string_view path);

}  // namespace dc::fs

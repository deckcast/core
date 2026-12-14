// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Forensic images in the Expert Witness Compression Format (EWF) of EnCase and other acquisition programs:
/// - E01 (EWF version 1) and S01 (SMART): the sectors of a disk, a drive or a disc.
/// - Ex01 (EWF version 2): the sectors of a disk, a drive or a disc.
/// - L01 (EWF version 1) and Lx01 (EWF version 2): logical evidence, a tree of files with their data.
///
/// An image is a set of segment files (.E01, .E02, ..., .EAA, ...). Each segment file holds sections. The media data
/// is kept in chunks (32 KiB by default), each one compressed with zlib or stored with an Adler-32 checksum. The
/// image keeps case facts (case number, examiner, notes) and the MD5 and SHA-1 digests of the media data that the
/// acquisition program calculated. verify_ewf() calculates the digests again and compares them.
///
/// The reader and the writer are written from public descriptions of the format. See docs/modules/fs.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <array>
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

/// The media type of an EWF image (the first byte of the volume section).
enum class EwfMedia : u8 {
    removable = 0x00,  ///< A removable drive, for example a USB stick or a floppy.
    fixed = 0x01,      ///< A fixed disk.
    optical = 0x03,    ///< A CD, DVD or BD.
    logical = 0x0E,    ///< Logical evidence (L01, Lx01): files, not sectors.
    memory = 0x10,     ///< Physical memory (RAM).
};

/// Gives the name of a media type, for example "Fixed disk".
[[nodiscard]] const char* to_string(EwfMedia media) noexcept;

/// The compression of the chunks of an image that write_ewf() makes.
enum class EwfCompression : u8 {
    none,  ///< Each chunk as it is, with an Adler-32 checksum.
    fast,  ///< zlib level 1. A chunk that does not become smaller is stored as it is.
    best,  ///< zlib level 9. A chunk that does not become smaller is stored as it is.
};

/// The case facts of an image. All texts are UTF-8. A text that the image does not have is empty.
struct EwfCase {
    std::string description;      ///< The description of the evidence ("a" in EWF, "nm" in EWF2).
    std::string case_number;      ///< The case number.
    std::string evidence_number;  ///< The evidence number.
    std::string examiner;         ///< The name of the examiner.
    std::string notes;            ///< The notes.
    std::string model;            ///< The model of the drive.
    std::string serial;           ///< The serial number of the drive.
    std::string label;            ///< The label of the drive.
    std::string app_version;      ///< The version of the acquisition program.
    std::string os;               ///< The operating system of the acquisition computer.
    std::string acquired;         ///< The acquisition date as the image keeps it (POSIX seconds or "Y M D h m s").
    std::string system_date;      ///< The date of the system clock at acquisition, as the image keeps it.
};

/// A range of sectors that the acquisition program could not read. The image holds zeros for them.
struct EwfErrorRange {
    u64 first{0};  ///< The first sector.
    u64 count{0};  ///< The number of sectors.
};

/// A session of an optical disc in an image.
struct EwfSession {
    u64 first{0};       ///< The first sector, as the image keeps it.
    bool audio{false};  ///< The session starts with an audio track. EnCase keeps no audio data.
};

/// The facts of an open image.
struct EwfInfo {
    int version{1};                   ///< 1 for EWF (E01, S01, L01), 2 for EWF2 (Ex01, Lx01).
    bool logical{false};              ///< Logical evidence (L01, Lx01).
    bool smart{false};                ///< A SMART image (S01).
    EwfMedia media{EwfMedia::fixed};  ///< The media type.
    u8 media_flags{0};                ///< The media flags: 01h image, 02h physical drive, 04h FastBloc, 08h Tableau.
    u32 bytes_per_sector{512};        ///< The bytes of one sector.
    u32 sectors_per_chunk{64};        ///< The sectors of one chunk.
    u64 sectors{0};                   ///< The sectors of the media.
    u64 chunks{0};                    ///< The chunks of the media data.
    u64 media_bytes{0};               ///< The bytes of the media data.
    usize segments{0};                ///< The segment files.
    u32 compression{0};               ///< The compression level (EWF: 0 none, 1 good, 2 best) or method (EWF2).
    std::array<u8, 16> set_id{};      ///< The identifier of the segment file set (a GUID), or zeros.
    EwfCase info;                     ///< The case facts.
    std::optional<std::array<u8, 16>> md5;     ///< The stored MD5 digest of the media data.
    std::optional<std::array<u8, 20>> sha1;    ///< The stored SHA-1 digest of the media data.
    std::vector<EwfErrorRange> errors;         ///< The sectors that the acquisition could not read.
    std::vector<EwfSession> sessions;          ///< The sessions of an optical disc.
    std::vector<std::filesystem::path> files;  ///< The segment files, in order.
};

/// The sectors of an EWF image (E01, Ex01, S01). Block N is sector N of the media. The image also gives the media
/// data of logical evidence (L01, Lx01) as bytes; LogicalEvidence reads the files from it. An EwfImage is read only.
/// One EwfImage must be used by one thread at a time.
class EwfImage final : public BlockSource {
public:
    /// Opens an image from its first segment file (.E01, .Ex01, .L01, .Lx01, .S01) and finds the other segment
    /// files next to it. It fails with not_found for a missing file or segment, with parse for a file that is not
    /// EWF or a damaged section, and with unsupported for an encrypted image or bzip2 chunks.
    [[nodiscard]] static Result<std::unique_ptr<EwfImage>> open(const std::filesystem::path& first);

    /// Closes the segment files.
    ~EwfImage() override;
    EwfImage(const EwfImage&) = delete;
    EwfImage& operator=(const EwfImage&) = delete;

    /// Gives the facts of the image.
    [[nodiscard]] const EwfInfo& info() const noexcept { return info_; }

    /// Gives the size of one sector.
    [[nodiscard]] u32 block_size() const noexcept override { return info_.bytes_per_sector; }
    /// Gives the number of sectors.
    [[nodiscard]] u64 block_count() const noexcept override { return info_.sectors; }
    /// Reads sectors. A chunk with a bad checksum gives ErrorCode::parse.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

    /// Reads bytes of the media data from a byte offset. The read must stay inside media_bytes.
    [[nodiscard]] Result<void> read_media(u64 offset, std::span<u8> out);

    /// Reads one chunk into out (at least the chunk size) and gives its bytes: the chunk size, or less for the last
    /// chunk. A chunk with a bad checksum or bad zlib data gives ErrorCode::parse.
    [[nodiscard]] Result<usize> read_chunk(u64 chunk, std::span<u8> out);

    /// Gives the bytes of one chunk.
    [[nodiscard]] usize chunk_bytes() const noexcept { return usize{info_.bytes_per_sector} * info_.sectors_per_chunk; }

    /// Gives the logical evidence text of an L01 or Lx01 image (UTF-8), or an empty text.
    [[nodiscard]] const std::string& ltree() const noexcept { return ltree_; }

private:
    struct Impl;
    /// Keeps the state that open() made.
    explicit EwfImage(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
    EwfInfo info_;
    std::string ltree_;
};

/// Opens an EWF image as a disc image: one Mode 1 track of 2048-byte sectors. An image of 512-byte sectors gives
/// four sectors of the image in each 2048-byte sector, as open_dmg() does. Logical evidence fails with unsupported.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_ewf(const std::filesystem::path& first);

/// The result of verify_ewf().
struct EwfVerifyReport {
    u64 chunks{0};                   ///< The chunks read.
    std::vector<u64> bad_chunks;     ///< The chunks with a bad checksum or bad zlib data (read as zeros).
    std::array<u8, 16> md5{};        ///< The MD5 digest of the media data.
    std::array<u8, 20> sha1{};       ///< The SHA-1 digest of the media data.
    std::optional<bool> md5_match;   ///< The digest agrees with the stored MD5. Empty when none is stored.
    std::optional<bool> sha1_match;  ///< The digest agrees with the stored SHA-1. Empty when none is stored.

    /// Tells if the image is good: no bad chunk, and each stored digest agrees.
    [[nodiscard]] bool ok() const noexcept {
        return bad_chunks.empty() && md5_match.value_or(true) && sha1_match.value_or(true);
    }
};

/// Reads all chunks of an image, checks each checksum, and calculates the MD5 and SHA-1 digests of the media data.
/// Then it compares them with the stored digests. The progress gives 0 to 1. It fails with conflict when cancel
/// becomes true, and with io for a failed read.
[[nodiscard]] Result<EwfVerifyReport> verify_ewf(EwfImage& image, const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// The options of write_ewf().
struct EwfWriteOptions {
    int version{1};                                    ///< 1 writes E01 (EnCase 6 layout), 2 writes Ex01 (EWF2).
    EwfCompression compression{EwfCompression::fast};  ///< The compression of the chunks.
    u32 chunk_bytes{32768};                            ///< The bytes of one chunk: a multiple of the block size.
    u64 segment_bytes{1500ULL << 20U};                 ///< The largest segment file (at least 1 MiB).
    EwfMedia media{EwfMedia::fixed};                   ///< The media type.
    bool physical{true};                               ///< The source is a physical drive, not a partition.
    EwfCase info;                                      ///< The case facts. Empty dates become the current time.
    std::vector<EwfErrorRange> errors;                 ///< The sectors that the source could not read.
};

/// The result of write_ewf().
struct EwfWriteReport {
    std::vector<std::filesystem::path> files;  ///< The segment files, in order.
    u64 chunks{0};                             ///< The chunks written.
    u64 media_bytes{0};                        ///< The bytes of the media data.
    std::array<u8, 16> md5{};                  ///< The MD5 digest of the media data (also in the image).
    std::array<u8, 20> sha1{};                 ///< The SHA-1 digest of the media data (also in the image).
};

/// Writes the blocks of a source as an EWF image. first is the first segment file; its extension is replaced by
/// .E01 (version 1) or .Ex01 (version 2), and the next segment files get the next extensions. The image keeps the
/// MD5 and SHA-1 digests of the data. The files are written under temporary names and renamed at the end. The
/// progress gives 0 to 1. It fails with invalid_argument for a chunk size that is not a multiple of the block size,
/// with unsupported when the build has no zlib and the options ask for compression, with io, and with conflict when
/// cancel becomes true.
[[nodiscard]] Result<EwfWriteReport> write_ewf(const std::filesystem::path& first, BlockSource& source,
                                               const EwfWriteOptions& options = {},
                                               const std::function<void(f64)>& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Writes the user data of the first data track of a disc image as an EWF image of an optical disc (2048-byte
/// sectors). It fails with invalid_argument for an image without a data track, and with the errors of write_ewf().
[[nodiscard]] Result<EwfWriteReport> write_ewf(const std::filesystem::path& first, DiscImage& image,
                                               EwfWriteOptions options = {},
                                               const std::function<void(f64)>& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Gives the name of segment file number (from 1) of an image: .E01 to .E99, then .EAA to .ZZZ (version 1), or
/// .Ex01 to .Ex99, then .ExAA to .EzZZ (version 2). logical gives L01 and Lx01 names; smart gives S01 names. The
/// result is empty past the last name.
[[nodiscard]] std::string ewf_segment_extension(usize number, int version, bool logical, bool smart = false);

/// The facts of one file or folder of logical evidence.
struct LogicalFileInfo {
    u64 id{0};           ///< The identifier of the entry in the image.
    std::string path;    ///< The path in the image, for example "/C/Users/notes.txt".
    bool folder{false};  ///< True for a folder.
    u64 size{0};         ///< The size of a file in bytes.
    u32 flags{0};        ///< The entry flags: 02h hidden, 04h system, 80h deleted, 02000000h folder, ...
    s64 created{0};      ///< The creation time, POSIX seconds, or 0.
    s64 accessed{0};     ///< The access time, POSIX seconds, or 0.
    s64 written{0};      ///< The modification time, POSIX seconds, or 0.
    s64 changed{0};      ///< The entry modification time, POSIX seconds, or 0.
    s64 deleted{0};      ///< The deletion time, POSIX seconds, or 0.
    std::string md5;     ///< The stored MD5 digest of the data (32 hexadecimal digits), or empty.
    std::string sha1;    ///< The stored SHA-1 digest of the data (40 hexadecimal digits), or empty.
};

/// The result of verify_logical().
struct LogicalVerifyReport {
    u64 files{0};                       ///< The files read.
    u64 checked{0};                     ///< The files with a stored digest that was compared.
    std::vector<std::string> mismatch;  ///< The paths whose data does not agree with the stored digest.
    std::vector<std::string> failed;    ///< The paths that could not be read, with the reason.
    EwfVerifyReport media;              ///< The check of the chunks and of the digests of all media data.

    /// Tells if all files and chunks are good.
    [[nodiscard]] bool ok() const noexcept { return mismatch.empty() && failed.empty() && media.ok(); }
};

/// The files and folders of logical evidence (L01, Lx01). The tree is read from the entry list of the image; the
/// data of each file comes from the media data through its extents. A LogicalEvidence is read only. One
/// LogicalEvidence must be used by one thread at a time.
class LogicalEvidence {
public:
    /// Opens logical evidence from its first segment file. It fails with invalid_argument for an image of sectors
    /// (E01, Ex01), and with the errors of EwfImage::open() and parse for a damaged entry list.
    [[nodiscard]] static Result<std::unique_ptr<LogicalEvidence>> open(const std::filesystem::path& first);

    /// Closes the image.
    ~LogicalEvidence();
    LogicalEvidence(const LogicalEvidence&) = delete;
    LogicalEvidence& operator=(const LogicalEvidence&) = delete;

    /// Gives the image.
    [[nodiscard]] EwfImage& image() noexcept { return *image_; }
    /// Gives the root folder. Entry::id is the index of the entry.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists a folder: the entries in the order of the image.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) const;
    /// Finds an entry from a path such as "/C/Users/notes.txt". The names must match exactly.
    [[nodiscard]] Result<Entry> find(std::string_view path) const;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result is the number of
    /// bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the facts of an entry.
    [[nodiscard]] Result<LogicalFileInfo> file_info(const Entry& entry) const;
    /// Gives the number of files and folders, without the root.
    [[nodiscard]] usize size() const noexcept;

    struct Node;

private:
    /// Keeps the image and the tree.
    LogicalEvidence(std::unique_ptr<EwfImage> image, std::vector<Node> nodes);
    /// Makes the Entry of a node.
    [[nodiscard]] Entry entry_of(usize index) const;

    std::unique_ptr<EwfImage> image_;
    std::vector<Node> nodes_;
    Entry root_;
};

/// Reads each file of logical evidence, compares its MD5 digest with the stored digest, and checks all chunks and
/// the digests of the media data. The progress gives 0 to 1. It fails with conflict when cancel becomes true.
[[nodiscard]] Result<LogicalVerifyReport> verify_logical(LogicalEvidence& evidence,
                                                         const std::function<void(f64)>& progress = {},
                                                         const std::atomic<bool>* cancel = nullptr);

/// One file or folder for write_logical().
struct LogicalSource {
    std::string path;            ///< The path in the image, with "/" between the names, for example "docs/a.txt".
    std::filesystem::path file;  ///< The file on the disk to read. Empty for a folder.
    bool folder{false};          ///< True for a folder.
    s64 written{0};              ///< The modification time, POSIX seconds, or 0.
};

/// The options of write_logical().
struct LogicalWriteOptions {
    EwfCompression compression{EwfCompression::fast};  ///< The compression of the chunks.
    u64 segment_bytes{1500ULL << 20U};                 ///< The largest segment file (at least 1 MiB).
    EwfCase info;                                      ///< The case facts.
};

/// Gives the sources of the files and folders below a folder on the disk, with the paths relative to it (the
/// name of the folder is the first part). Symbolic links are not followed. It fails with not_found for a missing
/// folder and with io for a folder that cannot be listed.
[[nodiscard]] Result<std::vector<LogicalSource>> logical_sources(const std::filesystem::path& folder);

/// Writes files and folders as logical evidence (.L01, EWF version 1, EnCase 6 layout). Each file gets its MD5
/// digest in the entry list; the image gets the MD5 and SHA-1 digests of all media data. The parent folders of a
/// path are made when the list does not have them. The progress gives 0 to 1. It fails with invalid_argument for an
/// empty or bad path, with not_found and io for a file that cannot be read, and with conflict when cancel becomes
/// true.
[[nodiscard]] Result<EwfWriteReport> write_logical(const std::filesystem::path& first,
                                                   const std::vector<LogicalSource>& sources,
                                                   const LogicalWriteOptions& options = {},
                                                   const std::function<void(f64)>& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

/// Tells if a file is the first segment of an EWF image (from its first bytes).
[[nodiscard]] bool is_ewf_file(const std::filesystem::path& file);

}  // namespace dc::fs

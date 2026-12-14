// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The archive reader: the common parts, the choice of the format, and the formats of libarchive.

#include "deckcast/fs/archive.hpp"

#include "archive_internal.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#if DC_FS_HAVE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#ifndef _WIN32
#include <locale.h>
#include <clocale>
#endif
#endif

namespace dc::fs {

namespace {

/// The bytes that looks_like_archive() and open_archive() read from the start of a file.
constexpr usize kHeadBytes = 4096;
/// The size of the buffer of the reads that skip bytes.
[[maybe_unused]] constexpr usize kSkipBytes = 64 * 1024;

/// The magic bytes of an archive or a compressed file at a byte offset.
struct Magic {
    usize offset;            ///< The byte offset of the magic bytes.
    std::string_view bytes;  ///< The magic bytes.
};

/// The magic bytes of the formats of libarchive that open_archive() opens.
constexpr std::array<Magic, 24> kMagics{{
    {0, std::string_view("PK\x03\x04", 4)},          // ZIP
    {0, std::string_view("PK\x05\x06", 4)},          // empty ZIP
    {0, std::string_view("PK\x07\x08", 4)},          // spanned ZIP
    {0, std::string_view("7z\xBC\xAF\x27\x1C", 6)},  // 7z
    {0, std::string_view("Rar!\x1A\x07", 6)},        // RAR 1.5 to 5
    {257, std::string_view("ustar", 5)},             // TAR
    {0, std::string_view("070707", 6)},              // CPIO odc
    {0, std::string_view("070701", 6)},              // CPIO newc
    {0, std::string_view("070702", 6)},              // CPIO crc
    {0, std::string_view("\xC7\x71", 2)},            // CPIO binary, little-endian
    {0, std::string_view("\x71\xC7", 2)},            // CPIO binary, big-endian
    {0, std::string_view("MSCF", 4)},                // CAB
    {0, std::string_view("xar!", 4)},                // XAR
    {0, std::string_view("!<arch>\n", 8)},           // AR
    {0, std::string_view("\xED\xAB\xEE\xDB", 4)},    // RPM
    {0, std::string_view("WARC/", 5)},               // WARC
    {0, std::string_view("\x1F\x8B", 2)},            // gzip
    {0, std::string_view("BZh", 3)},                 // bzip2
    {0, std::string_view("\xFD"
                         "7zXZ\x00",
                         6)},                      // xz
    {0, std::string_view("LZIP", 4)},              // lzip
    {0, std::string_view("\x1F\x9D", 2)},          // compress
    {0, std::string_view("\x28\xB5\x2F\xFD", 4)},  // zstd
    {0, std::string_view("\x04\x22\x4D\x18", 4)},  // LZ4
    {0, std::string_view("\x5D\x00\x00", 3)},      // lzma (alone)
}};

/// Tells if the first bytes of a file have the magic bytes of a format of libarchive. LHA has its method at byte 2.
bool has_magic(std::span<const u8> head) {
    const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());
    for (const Magic& m : kMagics) {
        if (text.size() >= m.offset + m.bytes.size() && text.substr(m.offset, m.bytes.size()) == m.bytes) {
            return true;
        }
    }
    return text.size() >= 7 && text[2] == '-' && text[3] == 'l' && (text[4] == 'h' || text[4] == 'z') && text[6] == '-';
}

/// Reads the first bytes of a file, with zeros after its end.
Result<std::pair<std::array<u8, kHeadBytes>, u64>> read_head(const std::filesystem::path& file) {
    auto opened = detail::RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    std::array<u8, kHeadBytes> head{};
    if (auto ok = opened.value()->read_padded(0, head); !ok) {
        return ok.error();
    }
    return std::pair{head, opened.value()->size()};
}

#if DC_FS_HAVE_LIBARCHIVE

/// Gives the name of the file in a compressed file with no archive: the name without the extension of the
/// compression (".tgz" gives ".tar").
std::string inner_name(const std::filesystem::path& file) {
    std::string name = file.filename().string();
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    for (const std::string_view ext : {".tgz", ".tbz2", ".tbz", ".txz", ".tlz", ".tzst"}) {
        if (lower.ends_with(ext)) {
            return name.substr(0, name.size() - ext.size()) + ".tar";
        }
    }
    for (const std::string_view ext : {".gz", ".bz2", ".xz", ".lzma", ".lz", ".z", ".zst", ".lz4", ".gzip"}) {
        if (lower.ends_with(ext) && lower.size() > ext.size()) {
            return name.substr(0, name.size() - ext.size());
        }
    }
    return name.empty() ? std::string("data") : name;
}

#ifndef _WIN32
/// Gives a locale whose character type is UTF-8, or 0 when the system has none.
locale_t utf8_locale() {
    static const locale_t kLocale = [] {
        for (const char* name : {"C.UTF-8", "C.utf8", "UTF-8", "en_US.UTF-8"}) {
            if (locale_t made = newlocale(LC_CTYPE_MASK, name, static_cast<locale_t>(nullptr)); made != nullptr) {
                return made;
            }
        }
        return static_cast<locale_t>(nullptr);
    }();
    return kLocale;
}

/// Uses a UTF-8 locale in this thread for its scope. libarchive changes names to the locale of the thread, and it
/// drops a name that it cannot change (for example a name that is not ASCII in the "C" locale).
class Utf8Scope {
public:
    /// Selects the UTF-8 locale for this thread.
    Utf8Scope() noexcept : old_(utf8_locale() != nullptr ? uselocale(utf8_locale()) : nullptr) {}
    /// Selects the locale of the thread from before.
    ~Utf8Scope() {
        if (old_ != nullptr) {
            uselocale(old_);
        }
    }
    Utf8Scope(const Utf8Scope&) = delete;
    Utf8Scope& operator=(const Utf8Scope&) = delete;

private:
    locale_t old_;
};
#else
/// Windows: libarchive keeps names as UTF-16, so it needs no locale.
class Utf8Scope {
public:
    /// Does nothing. The constructor is not trivial, so that a scope variable is not an unused variable.
    Utf8Scope() noexcept {}
    /// Does nothing.
    ~Utf8Scope() {}
    Utf8Scope(const Utf8Scope&) = delete;
    Utf8Scope& operator=(const Utf8Scope&) = delete;
};
#endif

/// Closes and frees a libarchive reader.
struct ArchiveCloser {
    /// Frees the reader.
    void operator()(archive* a) const noexcept { archive_read_free(a); }
};
/// A libarchive reader that is freed at the end of its scope.
using ArchivePtr = std::unique_ptr<archive, ArchiveCloser>;

/// Gives the format of a libarchive format code.
ArchiveFormat format_of(int code) {
    switch (code & ARCHIVE_FORMAT_BASE_MASK) {
        case ARCHIVE_FORMAT_ZIP: return ArchiveFormat::zip;
        case ARCHIVE_FORMAT_7ZIP: return ArchiveFormat::seven_zip;
        case ARCHIVE_FORMAT_RAR: return ArchiveFormat::rar;
        case ARCHIVE_FORMAT_RAR_V5: return ArchiveFormat::rar5;
        case ARCHIVE_FORMAT_TAR: return ArchiveFormat::tar;
        case ARCHIVE_FORMAT_CPIO: return ArchiveFormat::cpio;
        case ARCHIVE_FORMAT_CAB: return ArchiveFormat::cab;
        case ARCHIVE_FORMAT_LHA: return ArchiveFormat::lha;
        case ARCHIVE_FORMAT_XAR: return ArchiveFormat::xar;
        case ARCHIVE_FORMAT_AR: return ArchiveFormat::ar;
        case ARCHIVE_FORMAT_ISO9660: return ArchiveFormat::iso9660;
        case ARCHIVE_FORMAT_WARC: return ArchiveFormat::warc;
        case ARCHIVE_FORMAT_RAW: return ArchiveFormat::compressed;
        default: return ArchiveFormat::unknown;
    }
}

/// Gives the text of the last error of a reader.
std::string error_text(archive* a) {
    const char* text = archive_error_string(a);
    return text != nullptr ? std::string(text) : std::string("unknown error");
}

/// Makes a reader of a file. raw opens one compressed file with no archive in it.
Result<ArchivePtr> open_reader(const std::filesystem::path& file, bool raw, const std::string& password) {
    ArchivePtr a(archive_read_new());
    if (!a) {
        return fail(ErrorCode::internal, "libarchive could not make a reader");
    }
    // Only the decoders inside libarchive: no filter that starts an outside program.
    archive_read_support_filter_bzip2(a.get());
    archive_read_support_filter_compress(a.get());
    archive_read_support_filter_gzip(a.get());
    archive_read_support_filter_lz4(a.get());
    archive_read_support_filter_lzip(a.get());
    archive_read_support_filter_lzma(a.get());
    archive_read_support_filter_xz(a.get());
    archive_read_support_filter_zstd(a.get());
    archive_read_support_filter_rpm(a.get());
    archive_read_support_filter_uu(a.get());
    if (raw) {
        archive_read_support_format_raw(a.get());
    } else {
        archive_read_support_format_7zip(a.get());
        archive_read_support_format_ar(a.get());
        archive_read_support_format_cab(a.get());
        archive_read_support_format_cpio(a.get());
        archive_read_support_format_iso9660(a.get());
        archive_read_support_format_lha(a.get());
        archive_read_support_format_rar(a.get());
        archive_read_support_format_rar5(a.get());
        archive_read_support_format_tar(a.get());
        archive_read_support_format_warc(a.get());
        archive_read_support_format_xar(a.get());
        archive_read_support_format_zip(a.get());
    }
    if (!password.empty()) {
        archive_read_add_passphrase(a.get(), password.c_str());
    }
#ifdef _WIN32
    const int r = archive_read_open_filename_w(a.get(), file.c_str(), kSkipBytes);
#else
    const int r = archive_read_open_filename(a.get(), file.c_str(), kSkipBytes);
#endif
    if (r != ARCHIVE_OK) {
        return fail(ErrorCode::parse,
                    "libarchive could not open " + detail::name_of(file) + ": " + error_text(a.get()));
    }
    return a;
}

/// Converts wide characters (UTF-16 on Windows, UTF-32 elsewhere) to UTF-8. A bad surrogate becomes U+FFFD.
std::string wide_to_utf8(const wchar_t* text) {
    std::string out;
    for (const wchar_t* p = text; *p != 0; ++p) {
        auto cp = static_cast<u32>(*p);
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp >= 0xD800 && cp < 0xDC00 && p[1] >= 0xDC00 && p[1] < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<u32>(p[1]) - 0xDC00);
                ++p;
            }
        }
        if ((cp >= 0xD800 && cp < 0xE000) || cp > 0x10FFFF) {
            cp = 0xFFFD;
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

/// Gives a text of an entry in UTF-8 from the first of its forms that libarchive gives: UTF-8, wide characters
/// (libarchive cannot make UTF-8 of some names when the locale of the program is "C"), or the bytes of the archive.
std::string entry_text(const char* utf8, const wchar_t* wide, const char* bytes) {
    if (utf8 != nullptr) {
        return utf8;
    }
    if (wide != nullptr) {
        return wide_to_utf8(wide);
    }
    return bytes != nullptr ? std::string(bytes) : std::string();
}

/// Gives the path of an entry in UTF-8.
std::string entry_path(archive_entry* e) {
    return entry_text(archive_entry_pathname_utf8(e), archive_entry_pathname_w(e), archive_entry_pathname(e));
}

/// The archives that libarchive reads.
class LibArchive final : public Archive {
public:
    /// Lists the entries of the archive. raw opens one compressed file.
    static Result<std::unique_ptr<Archive>> open(const std::filesystem::path& file, bool raw,
                                                 const ArchiveOptions& options) {
        const Utf8Scope utf8;
        auto reader = open_reader(file, raw, options.password);
        if (!reader) {
            return reader.error();
        }
        std::unique_ptr<LibArchive> out(new LibArchive(file, raw, options));
        if (auto ok = out->scan(reader.value().get()); !ok) {
            return ok.error();
        }
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads bytes of a file. It goes on from the last read when it can, and starts again from the start of the
    /// archive when the read is before it.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size()) {
            return fail(ErrorCode::invalid_argument, "The archive has no entry of this index");
        }
        const ArchiveEntry& entry = entries_[index];
        if (entry.folder) {
            return fail(ErrorCode::invalid_argument, "The entry is a folder");
        }
        if (fork == ArchiveFork::resource || offset >= entry.size || out.empty()) {
            return usize{0};
        }
        const s64 ordinal = ordinals_[index];
        if (ordinal < 0) {
            return usize{0};
        }
        const Utf8Scope utf8;
        if (!current_ || current_ordinal_ > ordinal || (current_ordinal_ == ordinal && offset < position_)) {
            auto reader = open_reader(file_, raw_, password_);
            if (!reader) {
                return reader.error();
            }
            current_ = std::move(reader).value();
            current_ordinal_ = -1;
        }
        while (current_ordinal_ < ordinal) {
            archive_entry* e = nullptr;
            const int r = archive_read_next_header(current_.get(), &e);
            if (r != ARCHIVE_OK && r != ARCHIVE_WARN) {
                return drop(entry, "libarchive could not find the file");
            }
            ++current_ordinal_;
            position_ = 0;
        }
        std::vector<u8> skip;
        while (position_ < offset) {
            skip.resize(static_cast<usize>(std::min<u64>(kSkipBytes, offset - position_)));
            const la_ssize_t n = archive_read_data(current_.get(), skip.data(), skip.size());
            if (n < 0) {
                return drop(entry, "libarchive could not read the file");
            }
            if (n == 0) {
                return usize{0};
            }
            position_ += static_cast<u64>(n);
        }
        // Some readers (XAR) give more bytes than the size in the archive: the read stops at the size.
        out = out.first(static_cast<usize>(std::min<u64>(out.size(), entry.size - offset)));
        usize done = 0;
        while (done < out.size()) {
            const la_ssize_t n = archive_read_data(current_.get(), out.data() + done, out.size() - done);
            if (n < 0) {
                return drop(entry, "libarchive could not read the file");
            }
            if (n == 0) {
                break;
            }
            done += static_cast<usize>(n);
            position_ += static_cast<u64>(n);
        }
        return done;
    }

private:
    /// Keeps the path and the password for the reads.
    LibArchive(std::filesystem::path file, bool raw, const ArchiveOptions& options)
        : file_(std::move(file)), raw_(raw), password_(options.password), max_entries_(options.max_entries) {}

    /// Closes the reader after a failed read and gives the error: invalid_argument for an encrypted file.
    Error drop(const ArchiveEntry& entry, const std::string& what) {
        std::string text = current_ ? error_text(current_.get()) : std::string();
        current_.reset();
        if (entry.encrypted) {
            return fail(ErrorCode::invalid_argument, password_.empty() ? "The file is encrypted: give its password"
                                                                       : "The password of the archive is wrong");
        }
        return fail(ErrorCode::io, what + " " + entry.path + ": " + text);
    }

    /// Counts the bytes of the data of the current entry, for entries whose size the archive does not give.
    Result<u64> count_data(archive* a) {
        std::vector<u8> buffer(kSkipBytes);
        u64 total = 0;
        for (;;) {
            const la_ssize_t n = archive_read_data(a, buffer.data(), buffer.size());
            if (n < 0) {
                return fail(ErrorCode::parse,
                            "libarchive could not read " + detail::name_of(file_) + ": " + error_text(a));
            }
            if (n == 0) {
                return total;
            }
            total += static_cast<u64>(n);
        }
    }

    /// Reads all headers, fills the entries, the format and the filters.
    Result<void> scan(archive* a) {
        std::vector<s64> ordinals;
        std::map<std::string, usize> by_path;
        std::vector<std::pair<usize, std::string>> hard_links;
        s64 ordinal = 0;
        for (;; ++ordinal) {
            archive_entry* e = nullptr;
            const int r = archive_read_next_header(a, &e);
            if (r == ARCHIVE_EOF) {
                break;
            }
            if (r != ARCHIVE_OK && r != ARCHIVE_WARN) {
                return fail(ErrorCode::parse,
                            "libarchive could not read " + detail::name_of(file_) + ": " + error_text(a));
            }
            if (entries_.size() >= max_entries_) {
                return fail(ErrorCode::parse, "The archive has too many entries");
            }
            if (ordinal == 0) {
                info_.format = format_of(archive_format(a));
            }
            ArchiveEntry out;
            out.path = raw_ ? inner_name(file_) : clean_archive_path(entry_path(e));
            const auto type = archive_entry_filetype(e);
            out.folder = type == AE_IFDIR;
            out.mode = static_cast<u32>(archive_entry_mode(e));
            out.encrypted = archive_entry_is_encrypted(e) != 0;
            if (archive_entry_mtime_is_set(e) != 0) {
                out.modified = detail::date_from_unix(archive_entry_mtime(e));
            }
            if (type == AE_IFLNK) {
                out.link =
                    entry_text(archive_entry_symlink_utf8(e), archive_entry_symlink_w(e), archive_entry_symlink(e));
            }
            if (!out.folder && type == AE_IFREG) {
                if (archive_entry_size_is_set(e) != 0 && !raw_) {
                    out.size = static_cast<u64>(std::max<la_int64_t>(0, archive_entry_size(e)));
                } else if (!out.encrypted) {
                    auto counted = count_data(a);
                    if (!counted) {
                        return counted.error();
                    }
                    out.size = counted.value();
                }
            }
            if (archive_entry_hardlink(e) != nullptr && !out.folder) {
                hard_links.emplace_back(entries_.size(), clean_archive_path(entry_text(archive_entry_hardlink_utf8(e),
                                                                                       archive_entry_hardlink_w(e),
                                                                                       archive_entry_hardlink(e))));
            }
            if (out.path.empty()) {
                continue;
            }
            by_path.emplace(out.path, entries_.size());
            entries_.push_back(std::move(out));
            ordinals.push_back(ordinal);
        }
        if (entries_.empty() && info_.format == ArchiveFormat::unknown) {
            info_.format = format_of(archive_format(a));
        }
        // A hard link reads the data of the entry that it names.
        for (const auto& [index, target] : hard_links) {
            if (const auto it = by_path.find(target); it != by_path.end() && it->second != index) {
                ordinals[index] = ordinals[it->second];
                entries_[index].size = entries_[it->second].size;
            }
        }
        for (int i = archive_filter_count(a) - 1; i >= 0; --i) {
            const char* name = archive_filter_name(a, i);
            if (name != nullptr && std::string_view(name) != "none") {
                info_.filters.emplace_back(name);
            }
        }
        info_.encrypted =
            archive_read_has_encrypted_entries(a) > 0 ||
            std::any_of(entries_.begin(), entries_.end(), [](const ArchiveEntry& x) { return x.encrypted; });
        const std::vector<usize> moved = finish_entries();
        ordinals_.assign(entries_.size(), -1);
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] != (std::numeric_limits<usize>::max)()) {
                ordinals_[moved[i]] = ordinals[i];
            }
        }
        return {};
    }

    std::filesystem::path file_;
    bool raw_;
    std::string password_;
    u64 max_entries_;
    std::vector<s64> ordinals_;  // The position of each entry in the archive, or -1 for an added folder.
    ArchivePtr current_;         // The reader of the last read.
    s64 current_ordinal_{-1};    // The entry that current_ is at.
    u64 position_{0};            // The bytes of that entry that current_ has read.
};

#endif

}  // namespace

/// Uses the days-from-civil algorithm of Howard Hinnant (public domain), in its reverse form.
DateTime detail::date_from_unix(s64 seconds) {
    DateTime out;
    if (seconds == 0) {
        return out;
    }
    s64 days = seconds / 86400;
    s64 rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    days += 719468;
    const s64 era = (days >= 0 ? days : days - 146096) / 146097;
    const s64 doe = days - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    const s64 year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    out.year = static_cast<int>(year);
    out.month = static_cast<int>(month);
    out.day = static_cast<int>(day);
    out.hour = static_cast<int>(rest / 3600);
    out.minute = static_cast<int>(rest / 60 % 60);
    out.second = static_cast<int>(rest % 60);
    return out;
}

/// Gives the names that the documentation uses.
const char* to_string(ArchiveFormat format) noexcept {
    switch (format) {
        case ArchiveFormat::zip: return "ZIP";
        case ArchiveFormat::seven_zip: return "7z";
        case ArchiveFormat::rar: return "RAR";
        case ArchiveFormat::rar5: return "RAR 5";
        case ArchiveFormat::tar: return "TAR";
        case ArchiveFormat::cpio: return "CPIO";
        case ArchiveFormat::cab: return "Cabinet";
        case ArchiveFormat::lha: return "LHA";
        case ArchiveFormat::xar: return "XAR";
        case ArchiveFormat::ar: return "AR";
        case ArchiveFormat::iso9660: return "ISO 9660";
        case ArchiveFormat::warc: return "WARC";
        case ArchiveFormat::compressed: return "Compressed file";
        case ArchiveFormat::macbinary: return "MacBinary";
        case ArchiveFormat::binhex: return "BinHex";
        case ArchiveFormat::applesingle: return "AppleSingle";
        case ArchiveFormat::appledouble: return "AppleDouble";
        case ArchiveFormat::cfb: return "Compound File";
        case ArchiveFormat::msi: return "Windows Installer";
        case ArchiveFormat::stuffit: return "StuffIt";
        case ArchiveFormat::stuffit5: return "StuffIt 5";
        case ArchiveFormat::squashfs: return "SquashFS";
        case ArchiveFormat::chm: return "CHM";
        case ArchiveFormat::arj: return "ARJ";
        case ArchiveFormat::unknown: break;
    }
    return "unknown";
}

/// Splits the path at "/" and "\", and joins the parts that are not empty and not ".".
std::string clean_archive_path(std::string_view path) {
    std::string out;
    usize start = 0;
    while (start <= path.size()) {
        usize end = path.find_first_of("/\\", start);
        if (end == std::string_view::npos) {
            end = path.size();
        }
        const std::string_view part = path.substr(start, end - start);
        if (!part.empty() && part != ".") {
            if (!out.empty()) {
                out += '/';
            }
            out += part;
        }
        start = end + 1;
    }
    return out;
}

/// Compares the cleaned path with the path of each entry.
Result<usize> Archive::find(std::string_view path) const {
    const std::string clean = clean_archive_path(path);
    for (usize i = 0; i < entries_.size(); ++i) {
        if (entries_[i].path == clean) {
            return i;
        }
    }
    return fail(ErrorCode::not_found, "The archive has no entry " + clean);
}

/// Keeps the first entry of each folder path, adds the missing parent folders, and counts the files and bytes.
std::vector<usize> Archive::finish_entries() {
    std::vector<usize> moved(entries_.size(), (std::numeric_limits<usize>::max)());
    std::vector<ArchiveEntry> kept;
    kept.reserve(entries_.size());
    std::map<std::string, usize, std::less<>> folders;
    for (usize i = 0; i < entries_.size(); ++i) {
        ArchiveEntry& e = entries_[i];
        if (e.folder) {
            if (const auto it = folders.find(e.path); it != folders.end()) {
                continue;
            }
            folders.emplace(e.path, kept.size());
        }
        moved[i] = kept.size();
        kept.push_back(std::move(e));
    }
    // Each parent of each entry is a folder.
    const usize listed = kept.size();
    for (usize i = 0; i < listed; ++i) {
        std::string parent = kept[i].path;
        for (usize slash = parent.rfind('/'); slash != std::string::npos; slash = parent.rfind('/')) {
            parent.resize(slash);
            if (folders.contains(parent)) {
                break;
            }
            folders.emplace(parent, kept.size());
            ArchiveEntry folder;
            folder.path = parent;
            folder.folder = true;
            kept.push_back(std::move(folder));
        }
    }
    entries_ = std::move(kept);
    info_.files = 0;
    info_.bytes = 0;
    for (const ArchiveEntry& e : entries_) {
        if (!e.folder) {
            ++info_.files;
            info_.bytes += e.size + e.resource_size;
        }
    }
    return moved;
}

/// Opens the Macintosh formats itself, the others through libarchive. A compressed file with no archive in it opens
/// as one file.
Result<std::unique_ptr<Archive>> open_archive(const std::filesystem::path& file, const ArchiveOptions& options) {
    auto head = read_head(file);
    if (!head) {
        return head.error();
    }
    const auto& [bytes, size] = head.value();
    const std::span<const u8> first(bytes.data(), static_cast<usize>(std::min<u64>(size, kHeadBytes)));
    if (u64 start = 0, length = 0; detail::macbinary_stuffit(first, size, start, length)) {
        return detail::open_stuffit(file, start, length, options);
    }
    ArchiveFormat mac = detail::sniff_mac_archive(first, size);
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    if (mac == ArchiveFormat::unknown && ext == ".hqx") {
        mac = ArchiveFormat::binhex;
    }
    if (mac != ArchiveFormat::unknown) {
        return detail::open_mac_archive(file, mac, options);
    }
    if (detail::sniff_cfb(first)) {
        return detail::open_cfb(file, options);
    }
    if (detail::sniff_stuffit(first)) {
        return detail::open_stuffit(file, 0, size, options);
    }
    if (detail::sniff_squashfs(first)) {
        return detail::open_squashfs(file, options);
    }
    if (detail::sniff_chm(first)) {
        return detail::open_chm(file, options);
    }
    // A self-extracting ARJ archive: a DOS or Windows one has an identification string; others (Linux) need ".arj".
    if (detail::sniff_arj(first) || detail::arj_sfx(first) || ext == ".arj") {
        return detail::open_arj(file, options);
    }
#if DC_FS_HAVE_LIBARCHIVE
    auto opened = LibArchive::open(file, false, options);
    if (opened) {
        return opened;
    }
    // One compressed file with no archive in it: libarchive found a filter but no format.
    if (has_magic(first)) {
        auto raw = LibArchive::open(file, true, options);
        if (raw && !raw.value()->info().filters.empty()) {
            return raw;
        }
    }
    return opened.error();
#else
    if (has_magic(first)) {
        return fail(ErrorCode::unsupported, "This build reads no archives of this format (no libarchive)");
    }
    return fail(ErrorCode::parse, "The file is not an archive");
#endif
}

/// Reads the first 4 KiB and checks the Macintosh formats and the magic bytes of the other formats.
bool looks_like_archive(const std::filesystem::path& file) {
    auto head = read_head(file);
    if (!head) {
        return false;
    }
    const auto& [bytes, size] = head.value();
    const std::span<const u8> first(bytes.data(), static_cast<usize>(std::min<u64>(size, kHeadBytes)));
    u64 start = 0;
    u64 length = 0;
    return detail::macbinary_stuffit(first, size, start, length) ||
           detail::sniff_mac_archive(first, size) != ArchiveFormat::unknown || detail::sniff_cfb(first) ||
           detail::sniff_stuffit(first) || detail::sniff_squashfs(first) || detail::sniff_chm(first) ||
           detail::sniff_arj(first) || detail::arj_sfx(first) || has_magic(first);
}

/// Lists the extensions of the formats of the reader.
const std::vector<std::string>& archive_extensions() {
    static const std::vector<std::string> kExtensions{
        ".zip", ".zipx", ".jar", ".apk", ".7z",     ".rar",     ".tar",    ".tgz",      ".tbz2", ".tbz",  ".txz",
        ".tlz", ".tzst", ".gz",  ".bz2", ".xz",     ".lzma",    ".lz",     ".z",        ".zst",  ".lz4",  ".cpio",
        ".cab", ".lha",  ".lzh", ".xar", ".pkg",    ".xip",     ".ar",     ".deb",      ".rpm",  ".warc", ".macbin",
        ".hqx", ".as",   ".msi", ".msm", ".msp",    ".sit",     ".sea",    ".squashfs", ".sqfs", ".sfs",  ".snap",
        ".chm", ".chi",  ".chq", ".chw", ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst"};
    return kExtensions;
}

}  // namespace dc::fs

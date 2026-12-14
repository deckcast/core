// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/recover.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::fs {

namespace {

/// A known file header: the extensions that use it, the byte offset of the magic, and the magic.
struct Header {
    std::string_view extensions;  ///< The extensions in lowercase, each with a space after it.
    usize at;                     ///< The byte offset of the magic in the file.
    std::string_view magic;       ///< The bytes of the magic.
};

/// The known headers. An extension can have more than one; the first that agrees wins.
constexpr std::array<Header, 21> kHeaders{{
    {"jpg jpeg jpe jfif ", 0, std::string_view("\xFF\xD8\xFF", 3)},
    {"png ", 0, std::string_view("\x89PNG\r\n\x1A\n", 8)},
    {"gif ", 0, "GIF8"},
    {"bmp ", 0, "BM"},
    {"tif tiff ", 0, std::string_view("II*\0", 4)},
    {"tif tiff ", 0, std::string_view("MM\0*", 4)},
    {"pdf ", 0, "%PDF"},
    {"zip docx xlsx pptx jar odt ods odp epub apk ", 0, std::string_view("PK\x03\x04", 4)},
    {"doc xls ppt msi ", 0, std::string_view("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)},
    {"wav ", 8, "WAVE"},
    {"avi ", 8, "AVI "},
    {"flac ", 0, "fLaC"},
    {"mp3 ", 0, "ID3"},
    {"ogg oga ogv opus ", 0, "OggS"},
    {"mp4 m4a m4v mov 3gp ", 4, "ftyp"},
    {"exe dll sys ", 0, "MZ"},
    {"gz tgz ", 0, std::string_view("\x1F\x8B", 2)},
    {"7z ", 0, std::string_view("7z\xBC\xAF\x27\x1C", 6)},
    {"rar ", 0, "Rar!"},
    {"bz2 ", 0, "BZh"},
    {"xz ", 0, std::string_view("\xFD\x37\x7A\x58\x5A", 5)},
}};

/// Gives the extension of a name in lowercase ASCII, without the dot, or empty text.
std::string extension_of(std::string_view name) {
    const usize dot = name.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= name.size()) {
        return {};
    }
    std::string ext(name.substr(dot + 1));
    for (auto& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

/// Tells if the list of extensions of a header has the extension.
bool lists(std::string_view extensions, const std::string& ext) {
    usize at = 0;
    while (at < extensions.size()) {
        const usize end = extensions.find(' ', at);
        if (extensions.substr(at, end - at) == ext) {
            return true;
        }
        at = end + 1;
    }
    return false;
}

}  // namespace

/// Gives the name of the kind.
const char* to_string(RecoveredKind kind) noexcept {
    switch (kind) {
        case RecoveredKind::deleted: return "deleted";
        case RecoveredKind::lost: return "lost";
        case RecoveredKind::earlier_session: return "earlier session";
    }
    return "deleted";
}

/// Gives the name of the confidence.
const char* to_string(Confidence confidence) noexcept {
    switch (confidence) {
        case Confidence::low: return "low";
        case Confidence::medium: return "medium";
        case Confidence::high: return "high";
    }
    return "low";
}

/// Copies from Entry::data when the file has no extents; else skips the extents before the offset, then copies from
/// each extent in turn.
Result<usize> read_recovered(BlockSource& source, const RecoveredFile& file, u64 offset, std::span<u8> out) {
    if (file.entry.folder) {
        return fail(ErrorCode::invalid_argument, file.entry.name + " is a folder");
    }
    if (offset >= file.entry.size || out.empty()) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.entry.size - offset);
    if (file.entry.extents.empty() && file.entry.data.size() >= file.entry.size) {
        std::copy_n(file.entry.data.begin() + static_cast<std::ptrdiff_t>(offset), static_cast<usize>(want),
                    out.begin());
        return static_cast<usize>(want);
    }
    u64 done = 0;
    u64 start = 0;  // The file offset of the extent.
    for (const auto& e : file.entry.extents) {
        if (done >= want) {
            break;
        }
        const u64 end = start + e.length;
        const u64 at = offset + done;
        if (at < end) {
            const u64 n = std::min(want - done, end - at);
            if (auto r = source.read_bytes(e.block + (at - start),
                                           out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !r.ok()) {
                return r.error();
            }
            done += n;
        }
        start = end;
    }
    if (done < want) {
        return fail(ErrorCode::parse, "The extents of " + file.entry.name + " are shorter than the file");
    }
    return static_cast<usize>(done);
}

/// Reads the extents in parts of 64 KiB and compares each byte with the first byte.
Result<bool> has_meaningful_data(BlockSource& source, const std::vector<Extent>& extents) {
    std::vector<u8> part(64 * 1024);
    bool any = false;
    u8 first = 0;
    for (const auto& e : extents) {
        for (u64 at = 0; at < e.length; at += part.size()) {
            const usize n = static_cast<usize>(std::min<u64>(part.size(), e.length - at));
            const std::span<u8> chunk(part.data(), n);
            if (auto r = source.read_bytes(e.block + at, chunk); !r.ok()) {
                return r.error();
            }
            if (!any) {
                first = chunk[0];
                any = true;
            }
            if (std::any_of(chunk.begin(), chunk.end(), [first](u8 b) { return b != first; })) {
                return true;
            }
        }
    }
    return false;
}

/// Finds the headers of the extension; an MP3 file can also start with a frame sync instead of ID3.
std::optional<bool> header_matches(std::string_view name, std::span<const u8> head) {
    const std::string ext = extension_of(name);
    if (ext.empty()) {
        return std::nullopt;
    }
    bool known = false;
    for (const auto& h : kHeaders) {
        if (!lists(h.extensions, ext)) {
            continue;
        }
        known = true;
        if (head.size() >= h.at + h.magic.size() &&
            std::memcmp(head.data() + h.at, h.magic.data(), h.magic.size()) == 0) {
            return true;
        }
    }
    if (!known) {
        return std::nullopt;
    }
    if (ext == "mp3" && head.size() >= 2 && head[0] == 0xFF && (head[1] & 0xE0U) == 0xE0U) {
        return true;
    }
    return false;
}

}  // namespace dc::fs

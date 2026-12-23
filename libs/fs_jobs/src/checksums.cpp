// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/base/output_files.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/fs_jobs/checksums.hpp>

#include <fstream>
#include <memory>
#include <span>

namespace dc::fs_jobs {

namespace {

/// Gives a value as hexadecimal digits with a width.
std::string hex_of(u64 value, int digits) {
    std::string s(static_cast<usize>(digits), '0');
    for (int i = digits - 1; i >= 0; --i) {
        s[static_cast<usize>(i)] = "0123456789abcdef"[value & 0xFU];
        value >>= 4U;
    }
    return s;
}

/// One selected digest: its kind, a function that adds bytes and a function that ends it in hexadecimal.
struct Digest {
    ChecksumKind kind{ChecksumKind::sha256};          ///< The kind.
    std::function<void(std::span<const u8>)> update;  ///< Adds bytes.
    std::function<std::string()> finish;              ///< Ends the digest and gives its hexadecimal digits.
};

/// Makes a digest from a state type, a function that ends the state and gives its hexadecimal digits.
template <typename H, typename F>
Digest make(ChecksumKind kind, F end) {
    auto state = std::make_shared<H>();
    return Digest{kind, [state](std::span<const u8> part) { state->update(part); },
                  [state, end] { return end(*state); }};
}

/// Makes the digest of a kind.
Digest make_digest(ChecksumKind kind) {
    switch (kind) {
        case ChecksumKind::crc16: return make<Crc16>(kind, [](Crc16& h) { return hex_of(h.value(), 4); });
        case ChecksumKind::crc32: return make<Crc32>(kind, [](Crc32& h) { return hex_of(h.value(), 8); });
        case ChecksumKind::crc64: return make<Crc64>(kind, [](Crc64& h) { return hex_of(h.value(), 16); });
        case ChecksumKind::md5: return make<Md5>(kind, [](Md5& h) { return h.finish_hex(); });
        case ChecksumKind::sha1: return make<Sha1>(kind, [](Sha1& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha256: return make<Sha256>(kind, [](Sha256& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha512: return make<Sha512>(kind, [](Sha512& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha3_256: return make<Sha3_256>(kind, [](Sha3_256& h) { return to_hex(h.finish()); });
        case ChecksumKind::blake2b: return make<Blake2b>(kind, [](Blake2b& h) { return to_hex(h.finish()); });
        case ChecksumKind::blake3: return make<Blake3>(kind, [](Blake3& h) { return to_hex(h.finish()); });
        case ChecksumKind::adler32: return make<Adler32>(kind, [](Adler32& h) { return hex_of(h.value(), 8); });
        case ChecksumKind::crc32c: return make<Crc32c>(kind, [](Crc32c& h) { return hex_of(h.value(), 8); });
        case ChecksumKind::xxh3_64: return make<Xxh3>(kind, [](Xxh3& h) { return hex_of(h.value64(), 16); });
        case ChecksumKind::xxh3_128: return make<Xxh3>(kind, [](Xxh3& h) { return to_hex(h.value128()); });
        case ChecksumKind::ed2k: return make<Ed2k>(kind, [](Ed2k& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha224: return make<Sha224>(kind, [](Sha224& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha384: return make<Sha384>(kind, [](Sha384& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha512_256: return make<Sha512_256>(kind, [](Sha512_256& h) { return to_hex(h.finish()); });
        case ChecksumKind::sha3_512: return make<Sha3_512>(kind, [](Sha3_512& h) { return to_hex(h.finish()); });
        case ChecksumKind::blake2s: return make<Blake2s>(kind, [](Blake2s& h) { return to_hex(h.finish()); });
    }
    return make<Sha256>(ChecksumKind::sha256, [](Sha256& h) { return to_hex(h.finish()); });
}

/// The kinds, their keys, names and extensions, in the order of kChecksumKinds.
struct KindText {
    ChecksumKind kind;      ///< The kind.
    const char* key;        ///< The name for the command line.
    const char* name;       ///< The name for the window.
    const char* extension;  ///< The extension of the checksum file.
};

/// The texts of each kind.
constexpr std::array<KindText, kChecksumKinds.size()> kKindTexts{{
    {ChecksumKind::crc16, "crc16", "CRC-16", ".crc16"},
    {ChecksumKind::crc32, "crc32", "CRC-32", ".sfv"},
    {ChecksumKind::crc32c, "crc32c", "CRC-32C", ".crc32c"},
    {ChecksumKind::crc64, "crc64", "CRC-64", ".crc64"},
    {ChecksumKind::adler32, "adler32", "Adler-32", ".adler32"},
    {ChecksumKind::xxh3_64, "xxh3", "XXH3-64", ".xxh3"},
    {ChecksumKind::xxh3_128, "xxh128", "XXH3-128", ".xxh128"},
    {ChecksumKind::md5, "md5", "MD5", ".md5"},
    {ChecksumKind::ed2k, "ed2k", "ED2K", ".ed2k"},
    {ChecksumKind::sha1, "sha1", "SHA-1", ".sha1"},
    {ChecksumKind::sha224, "sha224", "SHA-224", ".sha224"},
    {ChecksumKind::sha256, "sha256", "SHA-256", ".sha256"},
    {ChecksumKind::sha384, "sha384", "SHA-384", ".sha384"},
    {ChecksumKind::sha512, "sha512", "SHA-512", ".sha512"},
    {ChecksumKind::sha512_256, "sha512-256", "SHA-512/256", ".sha512-256"},
    {ChecksumKind::sha3_256, "sha3-256", "SHA3-256", ".sha3-256"},
    {ChecksumKind::sha3_512, "sha3-512", "SHA3-512", ".sha3-512"},
    {ChecksumKind::blake2s, "blake2s", "BLAKE2s", ".b2s"},
    {ChecksumKind::blake2b, "blake2b", "BLAKE2b", ".b2"},
    {ChecksumKind::blake3, "blake3", "BLAKE3", ".b3"},
}};

/// Another name that parse_checksum() takes for a kind.
struct KindAlias {
    const char* key;    ///< The name.
    ChecksumKind kind;  ///< The kind.
};

/// The other names of the kinds.
constexpr std::array kKindAliases{
    KindAlias{"sha3", ChecksumKind::sha3_256},
    KindAlias{"sha3_256", ChecksumKind::sha3_256},
    KindAlias{"b2", ChecksumKind::blake2b},
    KindAlias{"blake2", ChecksumKind::blake2b},
    KindAlias{"b3", ChecksumKind::blake3},
    KindAlias{"sfv", ChecksumKind::crc32},
    KindAlias{"xxh3-64", ChecksumKind::xxh3_64},
    KindAlias{"xxh64", ChecksumKind::xxh3_64},
    KindAlias{"xxh3-128", ChecksumKind::xxh3_128},
    KindAlias{"adler", ChecksumKind::adler32},
    KindAlias{"sha512256", ChecksumKind::sha512_256},
    KindAlias{"sha512_256", ChecksumKind::sha512_256},
    KindAlias{"sha3_512", ChecksumKind::sha3_512},
};

/// Gives the texts of a kind.
const KindText& text_of(ChecksumKind kind) noexcept {
    for (const auto& t : kKindTexts) {
        if (t.kind == kind) {
            return t;
        }
    }
    return kKindTexts[11];
}

}  // namespace

/// The digests of a ChecksumSet.
struct ChecksumSet::State {
    std::vector<Digest> digests;  ///< One for each kind of the set.
};

/// Makes a digest for each kind of the set.
ChecksumSet::ChecksumSet(const ChecksumKinds& kinds) : state_(std::make_unique<State>()) {
    for (const auto kind : kChecksumKinds) {
        if (kinds.has(kind)) {
            state_->digests.push_back(make_digest(kind));
        }
    }
}

/// Ends the digests.
ChecksumSet::~ChecksumSet() = default;

/// Takes the digests of another set.
ChecksumSet::ChecksumSet(ChecksumSet&&) noexcept = default;

/// Takes the digests of another set.
ChecksumSet& ChecksumSet::operator=(ChecksumSet&&) noexcept = default;

/// Gives the bytes to each digest.
void ChecksumSet::update(std::span<const u8> part) {
    for (auto& d : state_->digests) {
        d.update(part);
    }
}

/// Ends each digest.
std::array<std::string, kChecksumKinds.size()> ChecksumSet::finish() {
    std::array<std::string, kChecksumKinds.size()> hex;
    for (auto& d : state_->digests) {
        hex[static_cast<usize>(d.kind)] = d.finish();
    }
    return hex;
}

/// Gives the command-line name.
const char* checksum_key(ChecksumKind kind) noexcept {
    return text_of(kind).key;
}

/// Gives the window name.
const char* checksum_name(ChecksumKind kind) noexcept {
    return text_of(kind).name;
}

/// Gives the file extension.
const char* checksum_extension(ChecksumKind kind) noexcept {
    return text_of(kind).extension;
}

/// Compares the key, in lower case, with each name and with the other names of kKindAliases.
Result<ChecksumKind> parse_checksum(std::string_view key) {
    std::string k = text::ascii_lower(key);
    for (const auto kind : kChecksumKinds) {
        if (k == checksum_key(kind)) {
            return kind;
        }
    }
    for (const auto& alias : kKindAliases) {
        if (k == alias.key) {
            return alias.kind;
        }
    }
    std::string names;
    for (const auto& t : kKindTexts) {
        names += std::string(t.key) + ", ";
    }
    return fail(ErrorCode::invalid_argument, "Unknown checksum: " + std::string(key) + " (use " + names + "or all)");
}

/// Splits the list at the commas.
Result<ChecksumKinds> parse_checksum_list(std::string_view list) {
    ChecksumKinds kinds;
    if (list == "all") {
        return ChecksumKinds::all();
    }
    usize at = 0;
    while (at <= list.size()) {
        const auto comma = list.find(',', at);
        const auto item = list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
        if (!item.empty()) {
            auto kind = parse_checksum(item);
            if (!kind.ok()) {
                return kind.error();
            }
            kinds.set(kind.value());
        }
        if (comma == std::string_view::npos) {
            break;
        }
        at = comma + 1;
    }
    if (!kinds.any()) {
        return fail(ErrorCode::invalid_argument, "Give one or more checksums");
    }
    return kinds;
}

/// Reads the file in parts of 1 MiB and gives each part to the selected digests.
Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                const std::function<void(u64)>& progress, const std::atomic<bool>* cancel) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    ChecksumSet digests(kinds);
    std::vector<u8> buffer(usize{1} << 20U);
    u64 done = 0;
    while (in) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The checksum was cancelled");
        }
        in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto n = static_cast<usize>(in.gcount());
        if (n == 0) {
            break;
        }
        digests.update(std::span<const u8>(buffer.data(), n));
        done += n;
        if (progress) {
            progress(done);
        }
    }
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    FileDigests d;
    d.file = file;
    d.hex = digests.finish();
    return d;
}

/// Changes the byte count to a fraction of the file size.
Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                const JobControl& control) {
    std::error_code ignored;
    const auto size = std::filesystem::file_size(file, ignored);
    const u64 total = ignored ? 0 : static_cast<u64>(size);
    return digest_file(file, kinds, [&](u64 done) { control.report(done, total); }, control.cancel_flag());
}

namespace {

/// Gives the name of a file in a checksum file: its name field, or its file name.
std::string name_of(const FileDigests& d) {
    return d.name.empty() ? path_to_utf8(d.file.filename()) : d.name;
}

}  // namespace

/// Writes the SFV comment and lines, or one "digest  name" line for each file, with the escapes of md5sum.
std::string checksum_file_text(ChecksumKind kind, const std::vector<FileDigests>& digests, std::string_view generator) {
    std::string text;
    if (kind == ChecksumKind::crc32) {
        text += "; Generated by " + std::string(generator) + "\n";
        for (const auto& d : digests) {
            std::string crc = text::ascii_upper(d.of(kind));
            text += name_of(d) + " " + crc + "\n";
        }
        return text;
    }
    const char* prefix = kind == ChecksumKind::xxh3_64 ? "XXH3_" : "";
    for (const auto& d : digests) {
        const std::string name = name_of(d);
        if (name.find_first_of("\\\n\r") == std::string::npos) {
            text += prefix + d.of(kind) + "  " + name + "\n";
            continue;
        }
        std::string escaped;
        for (const char c : name) {
            escaped += c == '\\'   ? std::string("\\\\")
                       : c == '\n' ? std::string("\\n")
                       : c == '\r' ? std::string("\\r")
                                   : std::string(1, c);
        }
        text += "\\" + std::string(prefix) + d.of(kind) + "  " + escaped + "\n";
    }
    return text;
}

/// Writes one file for each kind of the set, in the order of kChecksumKinds. OutputFiles gives the files their names
/// when all are complete.
Result<std::vector<std::filesystem::path>> write_checksum_files(const std::filesystem::path& main,
                                                                const ChecksumKinds& kinds,
                                                                const std::vector<FileDigests>& digests,
                                                                std::string_view generator) {
    OutputFiles outputs;
    std::vector<std::filesystem::path> files;
    for (const auto kind : kChecksumKinds) {
        if (!kinds.has(kind)) {
            continue;
        }
        auto path = main;
        path += checksum_extension(kind);
        const auto part = outputs.add(path, true);
        if (!part.ok()) {
            return part.error();
        }
        std::ofstream out(part.value(), std::ios::binary | std::ios::trunc);
        out << checksum_file_text(kind, digests, generator);
        out.close();
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(path));
        }
        files.push_back(std::move(path));
    }
    if (auto saved = outputs.commit(); !saved.ok()) {
        return saved.error();
    }
    return files;
}

}  // namespace dc::fs_jobs

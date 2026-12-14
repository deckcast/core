// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_ewf: reads and writes EWF forensic images (E01, Ex01, L01). CI uses it to give images to libewf and to read the
// images that libewf makes; libewf is only a black box.
//
// Usage: dc_ewf info IMAGE
//        dc_ewf verify IMAGE
//        dc_ewf export IMAGE OUTPUT
//        dc_ewf write SOURCE OUTPUT [--v2] [--compression none|fast|best] [--chunk BYTES] [--segment BYTES]
//                     [--block BYTES] [--case TEXT] [--evidence TEXT] [--examiner TEXT] [--notes TEXT]
//        dc_ewf logical FOLDER OUTPUT [--compression none|fast|best] [--segment BYTES]
//        dc_ewf files IMAGE
// "verify" gives exit status 2 when a chunk is damaged or a stored digest does not agree. "export" writes the media
// data. "write" reads SOURCE as blocks of --block bytes (512 by default). "files" writes one line for each file of
// logical evidence: the path, the size and the MD5 of the data that the reader gives, separated by tab characters.

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/ewf.hpp>

#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace dc;
using namespace dc::fs;

/// Writes a failure and gives exit status 1.
int report(const Error& e) {
    std::fprintf(stderr, "%s\n", e.message.c_str());
    return 1;
}

/// Writes the facts of an image.
int info(const std::filesystem::path& path) {
    auto image = EwfImage::open(path);
    if (!image.ok()) {
        return report(image.error());
    }
    const auto& i = image.value()->info();
    std::printf("Version: %d\nLogical: %s\nMedia: %s\nBytes per sector: %u\nSectors per chunk: %u\n", i.version,
                i.logical ? "yes" : "no", to_string(i.media), i.bytes_per_sector, i.sectors_per_chunk);
    std::printf("Sectors: %llu\nChunks: %llu\nMedia bytes: %llu\nSegments: %zu\n",
                static_cast<unsigned long long>(i.sectors), static_cast<unsigned long long>(i.chunks),
                static_cast<unsigned long long>(i.media_bytes), i.segments);
    std::printf("Case number: %s\nEvidence number: %s\nDescription: %s\nExaminer: %s\nNotes: %s\n",
                i.info.case_number.c_str(), i.info.evidence_number.c_str(), i.info.description.c_str(),
                i.info.examiner.c_str(), i.info.notes.c_str());
    std::printf("Acquired: %s\nProgram: %s\nSystem: %s\n", i.info.acquired.c_str(), i.info.app_version.c_str(),
                i.info.os.c_str());
    std::printf("MD5: %s\nSHA-1: %s\n", i.md5 ? to_hex(*i.md5).c_str() : "-", i.sha1 ? to_hex(*i.sha1).c_str() : "-");
    for (const auto& e : i.errors) {
        std::printf("Read error: %llu +%llu\n", static_cast<unsigned long long>(e.first),
                    static_cast<unsigned long long>(e.count));
    }
    return 0;
}

/// Checks the chunks and the digests.
int verify(const std::filesystem::path& path) {
    auto image = EwfImage::open(path);
    if (!image.ok()) {
        return report(image.error());
    }
    if (image.value()->info().logical) {
        auto evidence = LogicalEvidence::open(path);
        if (!evidence.ok()) {
            return report(evidence.error());
        }
        auto r = verify_logical(*evidence.value());
        if (!r.ok()) {
            return report(r.error());
        }
        std::printf("Files: %llu, checked: %llu, mismatches: %zu, failed: %zu\n",
                    static_cast<unsigned long long>(r.value().files),
                    static_cast<unsigned long long>(r.value().checked), r.value().mismatch.size(),
                    r.value().failed.size());
        std::printf("MD5: %s\n", to_hex(r.value().media.md5).c_str());
        return r.value().ok() ? 0 : 2;
    }
    auto r = verify_ewf(*image.value());
    if (!r.ok()) {
        return report(r.error());
    }
    const auto& v = r.value();
    std::printf("Chunks: %llu, damaged: %zu\nMD5: %s (%s)\nSHA-1: %s (%s)\n", static_cast<unsigned long long>(v.chunks),
                v.bad_chunks.size(), to_hex(v.md5).c_str(),
                v.md5_match ? (*v.md5_match ? "agrees" : "DOES NOT AGREE") : "not stored", to_hex(v.sha1).c_str(),
                v.sha1_match ? (*v.sha1_match ? "agrees" : "DOES NOT AGREE") : "not stored");
    return v.ok() ? 0 : 2;
}

/// Writes the media data to a file.
int export_media(const std::filesystem::path& path, const std::filesystem::path& out_path) {
    auto image = EwfImage::open(path);
    if (!image.ok()) {
        return report(image.error());
    }
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    std::vector<u8> buffer(1U << 20U);
    const u64 total = image.value()->info().media_bytes;
    for (u64 at = 0; at < total;) {
        const usize n = static_cast<usize>(std::min<u64>(buffer.size(), total - at));
        if (auto r = image.value()->read_media(at, std::span<u8>(buffer).first(n)); !r.ok()) {
            return report(r.error());
        }
        out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n));
        at += n;
    }
    return out ? 0 : 1;
}

/// Gives the compression of a name.
EwfCompression compression_of(const std::string& name) {
    if (name == "none") {
        return EwfCompression::none;
    }
    return name == "best" ? EwfCompression::best : EwfCompression::fast;
}

/// Lists the files of logical evidence with the MD5 of the data that the reader gives.
int files(const std::filesystem::path& path) {
    auto opened = LogicalEvidence::open(path);
    if (!opened.ok()) {
        return report(opened.error());
    }
    auto& ev = *opened.value();
    std::vector<Entry> todo{ev.root()};
    std::vector<u8> buffer(1U << 20U);
    while (!todo.empty()) {
        const Entry e = todo.back();
        todo.pop_back();
        auto fi = ev.file_info(e);
        if (!fi.ok()) {
            return report(fi.error());
        }
        if (e.folder) {
            auto items = ev.list(e);
            if (!items.ok()) {
                return report(items.error());
            }
            todo.insert(todo.end(), items.value().rbegin(), items.value().rend());
            if (e.id != 0) {
                std::printf("%s\td\n", fi.value().path.c_str());
            }
            continue;
        }
        cd::Md5 md5;
        for (u64 off = 0; off < e.size;) {
            auto n = ev.read(e, off, buffer);
            if (!n.ok()) {
                return report(n.error());
            }
            md5.update(std::span<const u8>(buffer).first(n.value()));
            off += n.value();
        }
        std::printf("%s\tf\t%llu\t%s\n", fi.value().path.c_str(), static_cast<unsigned long long>(e.size),
                    md5.finish_hex().c_str());
    }
    return 0;
}

}  // namespace

/// Runs one command.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "Usage: dc_ewf info|verify|files IMAGE, dc_ewf export IMAGE OUTPUT, "
                     "dc_ewf write SOURCE OUTPUT [options], dc_ewf logical FOLDER OUTPUT [options]\n");
        return 1;
    }
    const std::string cmd = argv[1];
    const auto path = path_from_utf8(argv[2]);
    if (cmd == "info") {
        return info(path);
    }
    if (cmd == "verify") {
        return verify(path);
    }
    if (cmd == "files") {
        return files(path);
    }
    if (argc < 4) {
        std::fprintf(stderr, "%s needs an output\n", cmd.c_str());
        return 1;
    }
    const auto out = path_from_utf8(argv[3]);
    if (cmd == "export") {
        return export_media(path, out);
    }
    EwfWriteOptions options;
    LogicalWriteOptions logical;
    u32 block = 512;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        const std::string v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--v2") {
            options.version = 2;
            continue;
        }
        ++i;
        if (a == "--compression") {
            options.compression = compression_of(v);
            logical.compression = options.compression;
        } else if (a == "--chunk") {
            options.chunk_bytes = static_cast<u32>(std::stoul(v));
        } else if (a == "--segment") {
            options.segment_bytes = std::stoull(v);
            logical.segment_bytes = options.segment_bytes;
        } else if (a == "--block") {
            block = static_cast<u32>(std::stoul(v));
        } else if (a == "--case") {
            options.info.case_number = v;
        } else if (a == "--evidence") {
            options.info.evidence_number = v;
        } else if (a == "--examiner") {
            options.info.examiner = v;
        } else if (a == "--notes") {
            options.info.notes = v;
        } else {
            std::fprintf(stderr, "Unknown option %s\n", a.c_str());
            return 1;
        }
    }
    options.info.app_version = "dc_ewf";
    options.info.os = "DeckCast";
    logical.info = options.info;
    if (cmd == "write") {
        auto source = FileSource::open(path, block);
        if (!source.ok()) {
            return report(source.error());
        }
        auto r = write_ewf(out, *source.value(), options);
        if (!r.ok()) {
            return report(r.error());
        }
        for (const auto& f : r.value().files) {
            std::printf("%s\n", path_to_utf8(f).c_str());
        }
        return 0;
    }
    if (cmd == "logical") {
        auto sources = logical_sources(path);
        if (!sources.ok()) {
            return report(sources.error());
        }
        auto r = write_logical(out, sources.value(), logical);
        if (!r.ok()) {
            return report(r.error());
        }
        for (const auto& f : r.value().files) {
            std::printf("%s\n", path_to_utf8(f).c_str());
        }
        return 0;
    }
    std::fprintf(stderr, "Unknown command %s\n", cmd.c_str());
    return 1;
}

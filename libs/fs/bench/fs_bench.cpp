// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/d64.hpp>
#include <deckcast/fs/disc_containers.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/emu_e4.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/flux_map.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/hfs.hpp>
#include <deckcast/fs/hfsplus.hpp>
#include <deckcast/fs/imd.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/kryoflux.hpp>
#include <deckcast/fs/mbr_view.hpp>
#include <deckcast/fs/msa.hpp>
#include <deckcast/fs/nero.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/partition_report.hpp>
#include <deckcast/fs/pc98.hpp>
#include <deckcast/fs/photo_cd.hpp>
#include <deckcast/fs/photo_cd_writer.hpp>
#include <deckcast/fs/qdos.hpp>
#include <deckcast/fs/raw_image.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/sacd.hpp>
#include <deckcast/fs/scp.hpp>
#include <deckcast/fs/scrambled_image.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_header.hpp>
#include <deckcast/fs/volume_resize.hpp>
#include <deckcast/fs/volume_writer.hpp>
#include <deckcast/fs/wim_split.hpp>

#include <deckcast/base/types.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#ifdef DC_PHOTO_CD_VECTORS
#include <zlib.h>
#endif

#include "../src/volume_checker.hpp"
#include "../tests/arj_writer.hpp"
#include "../tests/chm_writer.hpp"
#include "../tests/emu_e4_image.hpp"
#include "../tests/exfat_image.hpp"
#include "../tests/hfe_writer.hpp"
#include "../tests/hfs_image.hpp"
#include "../tests/hfsplus_image.hpp"
#include "../tests/imd_writer.hpp"
#include "../tests/iso_builder.hpp"
#include "../tests/sacd_image.hpp"
#include "../tests/squashfs_writer.hpp"
#include "../tests/stuffit_writer.hpp"

using dc::s64;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::usize;

namespace {

/// Gives an image with 40 folders of 40 files each, like a disc of photos.
std::vector<u8> photo_disc() {
    std::vector<dc::fs::test::TestFolder> folders;
    std::vector<dc::fs::test::TestFile> files;
    for (int f = 0; f < 40; ++f) {
        const std::string name = "DIR" + std::to_string(f);
        folders.push_back({name, std::u16string(name.begin(), name.end())});
        for (int i = 0; i < 40; ++i) {
            const std::string file = "IMG" + std::to_string(i) + ".JPG";
            files.push_back(
                {name, file + ";1", std::u16string(file.begin(), file.end()), std::vector<u8>(64, 1), 0, false});
        }
    }
    return dc::fs::test::build_iso(folders, files);
}

/// Opens the volume and walks all folders. Explore and the image browser do this for each disc.
void BM_IsoWalk(benchmark::State& state) {
    dc::fs::MemorySource source(photo_disc(), 2048);
    s64 entries = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_iso9660(source);
        (void)volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++entries;
            return true;
        });
    }
    state.SetItemsProcessed(entries);
}
BENCHMARK(BM_IsoWalk);

/// Gives an image with Rock Ridge: a root folder with 2000 files, each with a long name (NM), a mode (PX) and a date
/// (TF), as genisoimage -R writes them.
std::vector<u8> rock_ridge_disc() {
    namespace t = dc::fs::test;
    constexpr dc::u32 kFiles = 2000;
    constexpr dc::u32 kRoot = 18;
    std::vector<std::vector<u8>> records;
    const auto su = [](const std::string& name) {
        std::vector<u8> out;
        const auto add = [&out](const char* sig, const std::vector<u8>& data) {
            out.insert(out.end(),
                       {static_cast<u8>(sig[0]), static_cast<u8>(sig[1]), static_cast<u8>(4 + data.size()), 1});
            out.insert(out.end(), data.begin(), data.end());
        };
        std::vector<u8> nm{0};
        nm.insert(nm.end(), name.begin(), name.end());
        add("NM", nm);
        std::vector<u8> px(32);
        t::both32(px.data(), 0100644);
        t::both32(px.data() + 8, 1);
        add("PX", px);
        add("TF", {0x02, 126, 12, 13, 10, 20, 30, 0});
        return out;
    };
    for (dc::u32 i = 0; i < kFiles; ++i) {
        std::vector<u8> r(255);
        const auto base = t::record(r.data(), 0, 0, 0, "F" + std::to_string(i) + ".JPG;1");
        const auto extra = su("A photo from the holiday number " + std::to_string(i) + ".jpg");
        std::copy(extra.begin(), extra.end(), r.begin() + static_cast<std::ptrdiff_t>(base));
        const auto length = base + extra.size() + ((base + extra.size()) % 2);
        r.resize(length);
        r[0] = static_cast<u8>(length);
        records.push_back(std::move(r));
    }
    // Place the records in blocks: a record does not cross the end of a block.
    std::vector<u8> folder(2048, 0);
    std::vector<u8> dot(64);
    const auto dot_length = t::record(dot.data(), kRoot, 0, 0x02, std::string(1, '\0'));
    const std::vector<u8> sp{'S', 'P', 7, 1, 0xBE, 0xEF, 0};
    std::copy(sp.begin(), sp.end(), dot.begin() + static_cast<std::ptrdiff_t>(dot_length));
    dot[0] = static_cast<u8>(dot_length + sp.size() + ((dot_length + sp.size()) % 2));
    usize at = 0;
    std::copy_n(dot.begin(), dot[0], folder.begin());
    at += dot[0];
    at += t::record(folder.data() + at, kRoot, 0, 0x02, std::string(1, '\1'));
    for (const auto& r : records) {
        if (at % 2048 + r.size() > 2048) {
            at = (at / 2048 + 1) * 2048;
        }
        if (at + r.size() > folder.size()) {
            folder.resize(folder.size() + 2048, 0);
        }
        std::copy(r.begin(), r.end(), folder.begin() + static_cast<std::ptrdiff_t>(at));
        at += r.size();
    }
    const auto folder_bytes = static_cast<dc::u32>(folder.size());
    t::both32(&folder[10], folder_bytes);
    t::both32(&folder[dot[0] + 10], folder_bytes);
    const auto blocks = kRoot + folder_bytes / 2048;
    std::vector<u8> img(static_cast<usize>(blocks) * 2048, 0);
    u8* pvd = &img[16 * 2048];
    pvd[0] = 1;
    std::memcpy(&pvd[1], "CD001", 5);
    pvd[6] = 1;
    t::both32(&pvd[80], blocks);
    t::both16(&pvd[128], 2048);
    t::record(&pvd[156], kRoot, folder_bytes, 0x02, std::string(1, '\0'));
    u8* term = &img[17 * 2048];
    term[0] = 255;
    std::memcpy(&term[1], "CD001", 5);
    term[6] = 1;
    std::copy(folder.begin(), folder.end(), img.begin() + std::ptrdiff_t{kRoot} * 2048);
    return img;
}

/// Opens a Rock Ridge volume and lists its root folder of 2000 files. The time is mostly the System Use entries.
void BM_IsoWalkRockRidge(benchmark::State& state) {
    dc::fs::MemorySource source(rock_ridge_disc(), 2048);
    s64 entries = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_iso9660(source);
        if (!volume.value().info().rock_ridge) {
            state.SkipWithError("The volume has no Rock Ridge");
            break;
        }
        entries += static_cast<s64>(volume.value().list(volume.value().root()).value().size());
    }
    state.SetItemsProcessed(entries);
}
BENCHMARK(BM_IsoWalkRockRidge);

/// Opens an HFS volume with 2000 files in 20 folders and walks it, as the image browser does for a Mac CD. The time
/// is mostly the catalog leaf records.
void BM_HfsOpenWalk(benchmark::State& state) {
    std::vector<dc::fs::test::HfsTestEntry> entries;
    dc::u32 id = 16;
    for (int f = 0; f < 20; ++f) {
        const dc::u32 folder = id++;
        entries.push_back({2, folder, "Folder " + std::to_string(f), true, {}});
        for (int i = 0; i < 100; ++i) {
            entries.push_back({folder, id++, "Photo " + std::to_string(i), false, std::vector<dc::u8>(100, 1)});
        }
    }
    dc::fs::MemorySource source(dc::fs::test::build_hfs("Bench", entries), 2048);
    s64 walked = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_hfs(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        (void)volume.value().walk([&walked](const std::string&, const dc::fs::Entry&) {
            ++walked;
            return true;
        });
    }
    state.SetItemsProcessed(walked);
}
BENCHMARK(BM_HfsOpenWalk);

/// Makes an HFS+ entry of the benchmarks.
dc::fs::test::HfsPlusTestEntry hfsplus_entry(dc::u32 parent, dc::u32 id, const std::string& name, bool folder,
                                             std::vector<dc::u8> data) {
    dc::fs::test::HfsPlusTestEntry e;
    e.parent = parent;
    e.id = id;
    e.name.assign(name.begin(), name.end());
    e.folder = folder;
    e.data = std::move(data);
    return e;
}

/// Opens an HFS+ volume with 2000 files in 20 folders (4 KiB catalog nodes, with index nodes) and walks it: the
/// B-tree search and the leaf records of each folder.
void BM_HfsPlusOpenWalk(benchmark::State& state) {
    std::vector<dc::fs::test::HfsPlusTestEntry> entries;
    dc::u32 id = 16;
    for (int f = 0; f < 20; ++f) {
        const dc::u32 folder = id++;
        entries.push_back(hfsplus_entry(2, folder, "Folder " + std::to_string(f), true, {}));
        for (int i = 0; i < 100; ++i) {
            entries.push_back(
                hfsplus_entry(folder, id++, "Photo " + std::to_string(i), false, std::vector<dc::u8>(100, 1)));
        }
    }
    dc::fs::test::HfsPlusTestOptions options;
    options.node_size = 4096;
    dc::fs::MemorySource source(dc::fs::test::build_hfsplus(entries, options), 512);
    s64 walked = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_hfsplus(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        (void)volume.value().walk([&walked](const std::string&, const dc::fs::Entry&) {
            ++walked;
            return true;
        });
    }
    state.SetItemsProcessed(walked);
}
BENCHMARK(BM_HfsPlusOpenWalk);

/// Makes an HFS+ volume with 2000 files in 20 folders (4 KiB catalog nodes, with index nodes) and a file of 2 MiB
/// with 4096 extents (most in the extents overflow file). The volume is made one time.
const std::vector<dc::u8>& hfsplus_check_volume() {
    static const std::vector<dc::u8> image = [] {
        std::vector<dc::fs::test::HfsPlusTestEntry> entries;
        dc::u32 id = 16;
        for (int f = 0; f < 20; ++f) {
            const dc::u32 folder = id++;
            entries.push_back(hfsplus_entry(2, folder, "Folder " + std::to_string(f), true, {}));
            for (int i = 0; i < 100; ++i) {
                entries.push_back(
                    hfsplus_entry(folder, id++, "Photo " + std::to_string(i), false, std::vector<dc::u8>(100, 1)));
            }
        }
        auto big = hfsplus_entry(2, id, "big.bin", false, std::vector<dc::u8>(2U << 20U, 7));
        big.fragmented = true;
        entries.push_back(big);
        dc::fs::test::HfsPlusTestOptions options;
        options.node_size = 4096;
        return dc::fs::test::build_hfsplus(entries, options);
    }();
    return image;
}

/// Checks the volume of hfsplus_check_volume() with check_hfsplus(): the B-trees, the catalog hierarchy, the forks
/// and the allocation file.
void BM_HfsPlusCheck(benchmark::State& state) {
    dc::fs::MemorySource source(hfsplus_check_volume(), 512);
    for (auto _ : state) {
        auto report = dc::fs::check_hfsplus(source);
        if (!report.ok() || !report.value().clean() || report.value().stats.files != 2001) {
            state.SkipWithError(report.ok() ? dc::fs::consistency_report_text(report.value()).c_str()
                                            : report.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}
BENCHMARK(BM_HfsPlusCheck)->Unit(benchmark::kMillisecond);

/// Reads a file of 8 MiB with 16384 extents (one for each 512-byte block, most in the extents overflow file) in 64 KiB
/// parts.
void BM_HfsPlusRead(benchmark::State& state) {
    auto big = hfsplus_entry(2, 16, "big.bin", false, std::vector<dc::u8>(8u << 20, 7));
    big.fragmented = true;
    dc::fs::MemorySource source(dc::fs::test::build_hfsplus({big}), 512);
    auto volume = dc::fs::open_hfsplus(source).value();
    const auto file = volume.find("/big.bin").value();
    std::vector<u8> buffer(64 << 10);
    for (auto _ : state) {
        for (u64 at = 0; at < file.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.read(file, at, buffer).value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(file.size));
}
BENCHMARK(BM_HfsPlusRead);

/// Makes a full 1541 disk image: one PRG file in all 664 free sectors, chained with an interleave of 10 on each track.
std::vector<dc::u8> d64_bench_disk() {
    std::vector<dc::u8> img(174848, 0);
    /// Gives the byte offset of a sector.
    const auto at = [](dc::u32 t, dc::u32 s) {
        return static_cast<dc::usize>(dc::fs::d64_sector_offset(t, s).value());
    };
    const dc::usize bam = at(18, 0);
    img[bam + 2] = 0x41;
    img[bam + 0xA5] = '2';
    img[bam + 0xA6] = 'A';
    std::vector<std::pair<dc::u32, dc::u32>> order;
    for (dc::u32 t = 1; t <= 35; ++t) {
        if (t == 18) {
            continue;
        }
        const dc::u32 n = dc::fs::d64_sectors_in_track(t);
        for (dc::u32 i = 0; i < n; ++i) {
            order.emplace_back(t, (i * 10) % n);
        }
    }
    for (dc::usize i = 0; i < order.size(); ++i) {
        const dc::usize p = at(order[i].first, order[i].second);
        img[p] = static_cast<dc::u8>(i + 1 < order.size() ? order[i + 1].first : 0);
        img[p + 1] = static_cast<dc::u8>(i + 1 < order.size() ? order[i + 1].second : 255);
    }
    const dc::usize dir = at(18, 1);
    img[dir + 2] = 0x82;
    img[dir + 3] = 1;
    img[dir + 4] = 0;
    std::fill_n(img.begin() + static_cast<std::ptrdiff_t>(dir + 5), 16, dc::u8{0xA0});
    std::copy_n("ALL", 3, img.begin() + static_cast<std::ptrdiff_t>(dir + 5));
    return img;
}

/// Opens a full 1541 disk image and reads its one file of 664 sectors in 64 KiB parts: the sector chain and the read.
void BM_D64OpenRead(benchmark::State& state) {
    dc::fs::MemorySource source(d64_bench_disk(), 1);
    std::vector<u8> buffer(64 << 10);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_d64(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        const auto file = volume.value().find("/ALL.prg").value();
        for (u64 at = 0; at < file.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.value().read(file, at, buffer).value());
        }
        bytes += static_cast<s64>(file.size);
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_D64OpenRead);

/// Opens an FFS disk of 1760 blocks with 20 files of 40 KiB in 4 folders and reads all files: the hash chains, the
/// extension blocks and the reads.
void BM_AmigaOpenRead(benchmark::State& state) {
    std::vector<dc::fs::AmigaNewFile> files;
    for (int d = 0; d < 4; ++d) {
        files.push_back({"Folder" + std::to_string(d), true, {}, ""});
        for (int f = 0; f < 5; ++f) {
            files.push_back({"Folder" + std::to_string(d) + "/File" + std::to_string(f), false,
                             std::vector<u8>(40 << 10, static_cast<u8>(d * 5 + f)), ""});
        }
    }
    dc::fs::MemorySource source(dc::fs::make_adf_image({}, files).value(), 512);
    std::vector<u8> buffer(40 << 10);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_amiga(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        auto walked = volume.value().walk(  /// Reads each file.
            [&](const std::string&, const dc::fs::Entry& e) {
                if (!e.folder) {
                    benchmark::DoNotOptimize(volume.value().read(e, 0, buffer).value());
                    bytes += static_cast<s64>(e.size);
                }
                return true;
            });
        benchmark::DoNotOptimize(walked.ok());
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_AmigaOpenRead);

/// Decodes the MFM cells of one double-density Amiga track (11 sectors) to its sectors.
void BM_AmigaTrackDecode(benchmark::State& state) {
    std::vector<std::vector<u8>> sectors(11, std::vector<u8>(512));
    for (usize s = 0; s < sectors.size(); ++s) {
        for (usize i = 0; i < 512; ++i) {
            sectors[s][i] = static_cast<u8>(s * 37 + i * 11);
        }
    }
    const auto cells = dc::fs::encode_amiga_mfm_track(10, sectors).value();
    for (auto _ : state) {
        auto found = dc::fs::decode_amiga_mfm_track(cells.bits, cells.count);
        benchmark::DoNotOptimize(found.data());
    }
    state.SetBytesProcessed(state.iterations() * 11 * 512);
}
BENCHMARK(BM_AmigaTrackDecode);

/// Opens a ProDOS 5.25-inch disk in DOS order with one sapling file of 100 blocks and reads the file: the sector
/// interleave and the index block.
void BM_Apple2ProdosRead(benchmark::State& state) {
    std::vector<u8> po(dc::fs::kApple2DiskBytes, 0);
    /// Gives a block of the ProDOS-order image.
    const auto blk = [&po](dc::usize b) { return po.data() + b * 512; };
    dc::u8* h = blk(2) + 4;
    h[0] = 0xF4;
    std::copy_n("WORK", 4, h + 1);
    h[0x1F] = 0x27;
    h[0x20] = 0x0D;
    h[0x23] = 6;
    h[0x25] = static_cast<dc::u8>(280 & 0xFF);
    h[0x26] = static_cast<dc::u8>(280 >> 8);
    dc::u8* e = blk(2) + 4 + 39;
    e[0] = 0x24;
    std::copy_n("DATA", 4, e + 1);
    e[0x11] = 8;
    const dc::u32 eof = 100 * 512;
    e[0x15] = static_cast<dc::u8>(eof);
    e[0x16] = static_cast<dc::u8>(eof >> 8);
    for (dc::u32 i = 0; i < 100; ++i) {
        blk(8)[i] = static_cast<dc::u8>(10 + i);
        std::fill_n(blk(10 + i), 512, static_cast<dc::u8>(i));
    }
    // DOS order: the physical sector of each logical sector of both orders gives the place of each sector.
    constexpr std::array<dc::u8, 16> kDos{0, 13, 11, 9, 7, 5, 3, 1, 14, 12, 10, 8, 6, 4, 2, 15};
    constexpr std::array<dc::u8, 16> kPro{0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15};
    std::vector<u8> img(po.size());
    for (dc::usize t = 0; t < 35; ++t) {
        for (dc::usize p = 0; p < 16; ++p) {
            const auto d = static_cast<dc::usize>(std::find(kDos.begin(), kDos.end(), kPro[p]) - kDos.begin());
            std::copy_n(po.begin() + static_cast<std::ptrdiff_t>((t * 16 + p) * 256), 256,
                        img.begin() + static_cast<std::ptrdiff_t>((t * 16 + d) * 256));
        }
    }
    dc::fs::MemorySource source(img, 256);
    std::vector<u8> buffer(eof);
    for (auto _ : state) {
        auto volume = dc::fs::open_apple2(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        const auto file = volume.value().find("DATA").value();
        benchmark::DoNotOptimize(volume.value().read(file, 0, buffer).value());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(eof));
}
BENCHMARK(BM_Apple2ProdosRead);

/// Opens an E format ADFS disk with 12 files of 48 KiB in 3 folders and reads all files: the new map, the directories
/// and the reads.
void BM_AdfsOpenRead(benchmark::State& state) {
    std::vector<dc::fs::AdfsNewFile> files;
    for (int d = 0; d < 3; ++d) {
        files.push_back({"Folder" + std::to_string(d), true, {}, 0xFFD, 0});
        for (int f = 0; f < 4; ++f) {
            files.push_back({"Folder" + std::to_string(d) + "/File" + std::to_string(f), false,
                             std::vector<u8>(48 << 10, static_cast<u8>(d * 4 + f)), 0xFFD, 0});
        }
    }
    dc::fs::MemorySource source(dc::fs::make_adfs_image(dc::fs::AdfsFormat::e, "Bench", files).value(), 1024);
    std::vector<u8> buffer(48 << 10);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_adfs(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        auto walked = volume.value().walk(  /// Reads each file.
            [&](const std::string&, const dc::fs::Entry& e) {
                if (!e.folder) {
                    benchmark::DoNotOptimize(volume.value().read(e, 0, buffer).value());
                    bytes += static_cast<s64>(e.size);
                }
                return true;
            });
        benchmark::DoNotOptimize(walked.ok());
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_AdfsOpenRead);

/// Makes a high density Ensoniq disk (3200 blocks) with one file of 1500 blocks in every second block, so that the
/// reader follows the FAT for each block.
std::vector<dc::u8> ensoniq_bench_disk() {
    constexpr dc::usize kB = 512;
    std::vector<dc::u8> img(3200 * kB, 0);
    /// Writes a big-endian value of n bytes.
    const auto put = [&img](dc::usize at, dc::u32 v, dc::usize n) {
        for (dc::usize i = 0; i < n; ++i) {
            img[at + i] = static_cast<dc::u8>(v >> (8 * (n - 1 - i)));
        }
    };
    put(kB + 10, 512, 4);
    put(kB + 14, 3200, 4);
    img[kB + 38] = 'I';
    img[kB + 39] = 'D';
    img[2 * kB + 28] = 'O';
    img[2 * kB + 29] = 'S';
    const dc::usize entry = 3 * kB;
    img[entry + 1] = 23;
    std::copy_n("BIG BANK    ", 12, img.begin() + entry + 2);
    put(entry + 14, 1500, 2);
    put(entry + 16, 1, 2);
    put(entry + 18, 100, 4);
    for (dc::u32 i = 0; i < 1500; ++i) {
        const dc::u32 block = 100 + 2 * i;
        put((5 + block / 170) * kB + (block % 170) * 3, i + 1 == 1500 ? 1 : block + 2, 3);
    }
    return img;
}

/// Opens an Ensoniq disk with a file of 1500 blocks that is not contiguous (the FAT chain) and reads the file in
/// 64 KiB parts.
void BM_EnsoniqRead(benchmark::State& state) {
    dc::fs::MemorySource source(ensoniq_bench_disk(), 512);
    std::vector<u8> buffer(64 << 10);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_ensoniq(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        const auto file = volume.value().find("/BIG BANK").value();
        for (u64 at = 0; at < file.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.value().read(file, at, buffer).value());
        }
        bytes += static_cast<s64>(file.size);
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_EnsoniqRead);

/// Makes new images in a loop and counts their bytes.
/// @param make Gives the result of one image maker.
template <class Make>
void run_image_maker(benchmark::State& state, const Make& make) {
    s64 bytes = 0;
    for (auto _ : state) {
        auto image = make();
        if (!image.ok()) {
            state.SkipWithError(image.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(image.value().data());
        bytes += static_cast<s64>(image.value().size());
    }
    state.SetBytesProcessed(bytes);
}

/// Gives files with the names "FILE0", "FILE1" and so on for an image maker.
/// @param fill Sets the type of one file.
template <class File, class Fill>
std::vector<File> bench_files(usize count, usize size, const Fill& fill) {
    std::vector<File> files(count);
    for (usize i = 0; i < count; ++i) {
        files[i].name = "FILE" + std::to_string(i);
        files[i].data.assign(size, static_cast<u8>(i + 1));
        fill(files[i]);
    }
    return files;
}

/// Gives 20 files with the size of a voice, which fill most of a two-sided Fairlight CMI disk.
std::vector<dc::fs::QdosNewFile> qdos_bench_files() {
    return bench_files<dc::fs::QdosNewFile>(20, 21888, [](auto& file) { file.suffix = "VC"; });
}

/// Makes a two-sided Fairlight CMI disk with 20 voices.
void BM_QdosMake(benchmark::State& state) {
    run_image_maker(state, [files = qdos_bench_files()] { return dc::fs::make_qdos_image(files); });
}
BENCHMARK(BM_QdosMake);

/// Makes a high density Akai S1000 floppy with 40 samples of 32 KiB.
void BM_AkaiMake(benchmark::State& state) {
    const auto files =
        bench_files<dc::fs::AkaiNewFile>(40, 32 << 10, [](auto& file) { file.type = dc::fs::kAkaiS1000Sample; });
    run_image_maker(state, [&] { return dc::fs::make_akai_image(dc::fs::AkaiFamily::s1000, true, files, "BENCH"); });
}
BENCHMARK(BM_AkaiMake);

/// Makes a high density Ensoniq floppy with 30 instruments of 48 KiB.
void BM_EnsoniqMake(benchmark::State& state) {
    const auto files = bench_files<dc::fs::EnsoniqNewFile>(30, 48 << 10, [](auto& file) { file.type = 3; });
    run_image_maker(state, [&] { return dc::fs::make_ensoniq_image(files, "BENCH", true); });
}
BENCHMARK(BM_EnsoniqMake);

/// Opens a Fairlight CMI disk with 20 voices (the check of the disk and the directory) and reads all the files.
void BM_QdosOpenRead(benchmark::State& state) {
    dc::fs::MemorySource source(dc::fs::make_qdos_image(qdos_bench_files()).value(), dc::fs::kQdosSectorBytes);
    std::vector<u8> buffer(21888);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_qdos(source);
        if (!dc::fs::has_qdos(source) || !volume.ok()) {
            state.SkipWithError("the disk does not open");
            break;
        }
        const auto files = volume.value().list(volume.value().root()).value();
        for (const auto& file : files) {
            bytes += static_cast<s64>(volume.value().read(file, 0, buffer).value());
        }
        benchmark::DoNotOptimize(buffer.data());
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_QdosOpenRead);

/// Decodes an ImageDisk file of a two-sided 8-inch disk (77 cylinders, 26 sectors of 128 bytes) into a flat image.
void BM_ImdDecode(benchmark::State& state) {
    const auto file = dc::fs::test::build_imd({}, dc::fs::make_qdos_image(qdos_bench_files()).value());
    run_image_maker(state, [&]() -> dc::Result<std::vector<u8>> {
        auto disk = dc::fs::decode_imd(file);
        return disk.ok() ? dc::Result<std::vector<u8>>(std::move(disk.value().image)) : disk.error();
    });
}
BENCHMARK(BM_ImdDecode);

/// Decodes the FM tracks of an HFE file of a two-sided 8-inch disk, where the file has two times the cell rate.
void BM_HfeDecodeFm(benchmark::State& state) {
    dc::fs::test::HfeLayout layout;
    layout.cylinders = 77;
    layout.sectors = 26;
    layout.size_code = 0;
    layout.fm = true;
    layout.wide_cells = true;
    const auto file = dc::fs::test::build_hfe(layout, dc::fs::make_qdos_image(qdos_bench_files()).value());
    run_image_maker(state, [&]() -> dc::Result<std::vector<u8>> {
        auto disk = dc::fs::decode_hfe(file);
        return disk.ok() ? dc::Result<std::vector<u8>>(std::move(disk.value().image)) : disk.error();
    });
}
BENCHMARK(BM_HfeDecodeFm);

/// Decodes the MFM tracks of an HFE file of a 1440 KiB floppy (80 cylinders, 2 sides, 18 sectors) into a flat image.
void BM_HfeDecode(benchmark::State& state) {
    dc::fs::test::HfeLayout layout;
    layout.sectors = 18;
    std::vector<u8> image(usize{80} * 2 * 18 * 512);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>(i * 37);
    }
    const auto file = dc::fs::test::build_hfe(layout, image);
    s64 bytes = 0;
    for (auto _ : state) {
        auto disk = dc::fs::decode_hfe(file);
        if (!disk.ok()) {
            state.SkipWithError(disk.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(disk.value().image.data());
        bytes += static_cast<s64>(file.size());
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_HfeDecode);

/// Opens a CP/M disk of 720 KB whose directory is full (one file of one record in each of the 256 entries) and reads
/// each file.
void BM_CpmOpen(benchmark::State& state) {
    const auto& f = *dc::fs::find_cpm_format("Amstrad PCW 720 KB");
    std::vector<u8> image(static_cast<usize>(f.bytes()), 0xE5);
    const usize dir = usize{f.reserved_tracks} * f.sectors * f.sector_bytes;
    for (dc::u32 n = 0; n < 256; ++n) {
        u8* e = image.data() + dir + usize{n} * 32;
        std::fill(e, e + 32, u8{0});
        std::snprintf(reinterpret_cast<char*>(e + 1), 12, "F%07uTXT", n);
        e[15] = 1;
        const dc::u32 block = 8 + n;
        e[16] = static_cast<u8>(block);
        e[17] = static_cast<u8>(block >> 8U);
    }
    dc::fs::MemorySource source(image, 512);
    std::vector<u8> buffer(128);
    for (auto _ : state) {
        auto volume = dc::fs::open_cpm(source, f);
        auto files = volume.value().list(volume.value().root());
        for (const auto& file : files.value()) {
            benchmark::DoNotOptimize(volume.value().read(file, 0, buffer));
        }
    }
    state.SetItemsProcessed(state.iterations() * 256);
}
BENCHMARK(BM_CpmOpen);

/// Decodes a D88 image of a 1.2 MB PC-98 disk to its sectors.
void BM_D88Decode(benchmark::State& state) {
    const dc::fs::Pc98Geometry g{77, 2, 8, 1024};
    std::vector<u8> image(usize{77} * 2 * 8 * 1024);
    for (usize i = 0; i < image.size(); ++i) {
        image[i] = static_cast<u8>(i * 13);
    }
    const auto d88 = dc::fs::encode_d88(image, g, 0x20).value();
    for (auto _ : state) {
        auto disk = dc::fs::decode_d88(d88);
        benchmark::DoNotOptimize(disk.value().image.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(image.size()));
}
BENCHMARK(BM_D88Decode);
/// Makes the Greaseweazle read stream of two revolutions of a 1.44 MB track (18 sectors), with an index pulse before
/// and after each revolution.
std::vector<u8> gw_bench_stream() {
    std::vector<std::vector<u8>> sectors(18, std::vector<u8>(512));
    for (usize s = 0; s < sectors.size(); ++s) {
        for (usize i = 0; i < 512; ++i) {
            sectors[s][i] = static_cast<u8>(i * 37 + s);
        }
    }
    dc::fs::MfmTrackLayout layout;
    layout.cells = 200000;
    const auto cells = dc::fs::encode_mfm_track(layout, sectors).value();
    const auto flux = dc::fs::cells_to_flux(cells, 1.0, 72000000);
    std::vector<dc::u32> two;
    for (int r = 0; r < 2; ++r) {
        two.insert(two.end(), flux.begin(), flux.end());
    }
    auto stream = dc::fs::encode_gw_flux(two, 72000000);
    // The write stream has no index pulses; put one at the start for the read.
    stream.insert(stream.begin(), {255, 1, 1, 1, 1, 1});
    return stream;
}

/// Decodes a Greaseweazle read of two revolutions of a 1.44 MB track to its sectors: the flux stream, the
/// phase-locked loop and the MFM decoder.
void BM_GwTrackDecode(benchmark::State& state) {
    const auto stream = gw_bench_stream();
    for (auto _ : state) {
        auto flux = dc::fs::decode_gw_flux(stream, 72000000);
        const auto cells = dc::fs::flux_to_cells(flux.value(), 1.0, 0);
        auto sectors = dc::fs::decode_mfm_track(cells.bits);
        benchmark::DoNotOptimize(sectors.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 2 * 18 * 512);
}
BENCHMARK(BM_GwTrackDecode)->Unit(benchmark::kMillisecond);

/// Encodes a 1.44 MB track as MFM cells and flux intervals, as a write does.
void BM_MfmTrackEncode(benchmark::State& state) {
    std::vector<std::vector<u8>> sectors(18, std::vector<u8>(512, 0x5A));
    dc::fs::MfmTrackLayout layout;
    layout.cells = 200000;
    for (auto _ : state) {
        const auto cells = dc::fs::encode_mfm_track(layout, sectors).value();
        auto flux = dc::fs::cells_to_flux(cells, 1.0, 72000000);
        benchmark::DoNotOptimize(flux.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 18 * 512);
}
BENCHMARK(BM_MfmTrackEncode)->Unit(benchmark::kMillisecond);

/// Decodes a KryoFlux stream file of two revolutions of a 1.44 MB track to its sectors: the stream blocks, the
/// index pulses, the phase-locked loop and the MFM decoder.
void BM_KryoFluxTrackDecode(benchmark::State& state) {
    auto gw = dc::fs::decode_gw_flux(gw_bench_stream(), 72000000).value();
    const auto stream = dc::fs::encode_kryoflux_stream(gw);
    for (auto _ : state) {
        auto flux = dc::fs::decode_kryoflux_stream(stream);
        const auto cells = dc::fs::flux_to_cells(flux.value().track, 1.0, 0);
        auto sectors = dc::fs::decode_mfm_track(cells.bits);
        benchmark::DoNotOptimize(sectors.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 2 * 18 * 512);
}
BENCHMARK(BM_KryoFluxTrackDecode)->Unit(benchmark::kMillisecond);

/// Decodes an SCP image of one 1.44 MB track (two revolutions) to its sectors: the file, the flux values, the
/// phase-locked loop and the MFM decoder.
void BM_ScpTrackDecode(benchmark::State& state) {
    const auto gw = dc::fs::decode_gw_flux(gw_bench_stream(), 72000000).value();
    const auto file = dc::fs::encode_scp(std::vector<dc::fs::FluxTrack>{gw}, 1, 0x33).value();
    for (auto _ : state) {
        auto scp = dc::fs::decode_scp(file);
        const auto cells = dc::fs::flux_to_cells(scp.value().tracks.begin()->second, 1.0, 0);
        auto sectors = dc::fs::decode_mfm_track(cells.bits);
        benchmark::DoNotOptimize(sectors.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 2 * 18 * 512);
}
BENCHMARK(BM_ScpTrackDecode)->Unit(benchmark::kMillisecond);

/// Makes the sector map of one 1.44 MB track side (two revolutions) from its flux and its decoded sectors: the
/// histogram of the flux intervals, the angle of each sector and the reads of each sector. The decode is outside the
/// loop, so the benchmark measures the map alone.
void BM_FluxSideMap(benchmark::State& state) {
    const auto gw = dc::fs::decode_gw_flux(gw_bench_stream(), 72000000).value();
    const auto sectors = dc::fs::decode_mfm_track(dc::fs::flux_to_cells(gw, 1.0, 0).bits);
    const dc::fs::FluxSideFacts facts{0, 0, 1.0, 1, 18};
    for (auto _ : state) {
        auto map = dc::fs::map_mfm_side(gw, facts, sectors);
        benchmark::DoNotOptimize(map.sectors.data());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(gw.flux.size()));
}
BENCHMARK(BM_FluxSideMap);

/// Computes the EDC of the 2064 bytes of a Mode 1 sector: the check of each data sector of a raw CD image.
void BM_CdEdc(benchmark::State& state) {
    std::vector<dc::u8> bytes(2064);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<dc::u8>(i * 31 + 7);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::fs::cd_edc(bytes));
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 2064);
}
BENCHMARK(BM_CdEdc);
/// Makes a 720 KB Atari ST image with runs and mixed data, so that some tracks are run-length encoded and others are
/// stored as they are.
std::vector<dc::u8> msa_bench_image() {
    std::vector<dc::u8> image(737280);
    for (dc::usize i = 0; i < image.size(); ++i) {
        const dc::usize track = i / 4608;
        image[i] = track % 3 == 0 ? static_cast<dc::u8>((i * 2654435761U) >> 24) : static_cast<dc::u8>(i / 300);
    }
    return image;
}

/// Encodes a 720 KB Atari ST image as an MSA file (ST-to-MSA runs).
void BM_MsaEncode(benchmark::State& state) {
    const auto image = msa_bench_image();
    for (auto _ : state) {
        auto msa = dc::fs::encode_msa(image, 9, 2);
        benchmark::DoNotOptimize(msa);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(image.size()));
}
BENCHMARK(BM_MsaEncode);

/// Decodes a 720 KB MSA file to its plain image.
void BM_MsaDecode(benchmark::State& state) {
    const auto msa = dc::fs::encode_msa(msa_bench_image(), 9, 2).value();
    for (auto _ : state) {
        auto disk = dc::fs::decode_msa(msa);
        benchmark::DoNotOptimize(disk);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 737280);
}
BENCHMARK(BM_MsaDecode);

/// Opens an E-mu E4 volume with clusters of 1 MiB and reads a bank of 8 MiB whose clusters are in reverse order, in
/// 64 KiB parts.
void BM_EmuE4Read(benchmark::State& state) {
    dc::fs::test::E4TestFolder folder{"Strings", {}};
    std::vector<dc::u32> chain;
    for (dc::u32 c = 8; c >= 1; --c) {
        chain.push_back(c);
    }
    folder.files.push_back({"Big Bank", "E4B0", std::vector<u8>(8u << 20, 7), chain});
    dc::fs::MemorySource source(dc::fs::test::build_emu_e4({folder}, 2048, 10), 512);
    std::vector<u8> buffer(64 << 10);
    s64 bytes = 0;
    for (auto _ : state) {
        auto volume = dc::fs::open_emu_e4(source);
        if (!volume.ok()) {
            state.SkipWithError(volume.error().message.c_str());
            break;
        }
        const auto file = volume.value().find("/Strings/Big Bank.E4B").value();
        for (u64 at = 0; at < file.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.value().read(file, at, buffer).value());
        }
        bytes += static_cast<s64>(file.size);
    }
    state.SetBytesProcessed(bytes);
}
BENCHMARK(BM_EmuE4Read);

/// Reads a file of 8 MiB in 64 KiB parts, as an extract does.
void BM_IsoRead(benchmark::State& state) {
    std::vector<dc::fs::test::TestFile> files;
    files.push_back({"", "BIG.BIN;1", u"big.bin", std::vector<u8>(8u << 20, 7), 0, false});
    dc::fs::MemorySource source(dc::fs::test::build_iso({}, files), 2048);
    auto volume = dc::fs::open_iso9660(source).value();
    const auto big = volume.find("/big.bin").value();
    std::vector<u8> buffer(64 << 10);
    for (auto _ : state) {
        for (u64 at = 0; at < big.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.read(big, at, buffer).value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(big.size));
}
BENCHMARK(BM_IsoRead);

/// Builds a volume with 1600 small files in 40 folders and both trees, as Create › Data disc does for a disc of
/// photos. The time is mostly the names, the sort and the folder records.
void BM_IsoBuildManyFiles(benchmark::State& state) {
    const dc::fs::DateTime when{2026, 12, 12, 3, 20, 0, 0};
    const auto reader = dc::fs::bytes_reader(std::vector<dc::u8>(64, 1));
    for (auto _ : state) {
        dc::fs::IsoBuilder b;
        for (int f = 0; f < 40; ++f) {
            for (int i = 0; i < 40; ++i) {
                (void)b.add_file("/Folder " + std::to_string(f) + "/Photo " + std::to_string(i) + ".jpg", 64, when,
                                 reader);
            }
        }
        dc::fs::MemorySink sink(2048);
        benchmark::DoNotOptimize(b.build(sink, {}).value().blocks);
    }
    state.SetItemsProcessed(state.iterations() * 1600);
}
BENCHMARK(BM_IsoBuildManyFiles);

/// Builds a volume with one file of 8 MiB, to measure the copy of file data into the sink.
void BM_IsoBuildData(benchmark::State& state) {
    const auto reader = dc::fs::bytes_reader(std::vector<dc::u8>(8U << 20, 7));
    for (auto _ : state) {
        dc::fs::IsoBuilder b;
        (void)b.add_file("/big.bin", 8U << 20, {}, reader);
        dc::fs::MemorySink sink(2048);
        benchmark::DoNotOptimize(b.build(sink, {}).value().blocks);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(8U << 20));
}
BENCHMARK(BM_IsoBuildData);

/// Builds a bridge volume (ISO 9660, Joliet and UDF 2.01) with 1600 small files in 40 folders. Compare it with
/// BM_IsoBuildManyFiles: the difference is the UDF entries, the file identifiers and their CRCs.
void BM_UdfBridgeManyFiles(benchmark::State& state) {
    const dc::fs::DateTime when{2026, 12, 12, 3, 20, 0, 0};
    const auto reader = dc::fs::bytes_reader(std::vector<dc::u8>(64, 1));
    dc::fs::IsoBuildOptions options;
    options.udf = dc::fs::UdfRevision::r2_01;
    for (auto _ : state) {
        dc::fs::IsoBuilder b;
        for (int f = 0; f < 40; ++f) {
            for (int i = 0; i < 40; ++i) {
                (void)b.add_file("/Folder " + std::to_string(f) + "/Photo " + std::to_string(i) + ".jpg", 64, when,
                                 reader);
            }
        }
        dc::fs::MemorySink sink(2048);
        benchmark::DoNotOptimize(b.build(sink, options).value().blocks);
    }
    state.SetItemsProcessed(state.iterations() * 1600);
}
BENCHMARK(BM_UdfBridgeManyFiles);

/// Reads a stereo SACD track of 10 seconds (750 frames, 6.7 MiB of DSD) from an image in memory. Copy and Explore do
/// this for each track of an SACD image.
void BM_SacdReadTrack(benchmark::State& state) {
    dc::fs::test::SacdTestDisc d;
    d.tracks = {dc::fs::test::SacdTestTrack{750, "Ten seconds", "", ""}};
    dc::fs::MemorySource src(dc::fs::test::build_sacd(d), 2048);
    const dc::fs::SacdDisc disc = dc::fs::read_sacd(src).value();
    const dc::fs::SacdArea& area = *disc.stereo;
    for (auto _ : state) {
        auto audio = dc::fs::read_sacd_track(src, disc, area, area.tracks[0]);
        benchmark::DoNotOptimize(audio.value().samples);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<s64>(750U * 2U * dc::fs::kSacdFrameBytes));
}
BENCHMARK(BM_SacdReadTrack);

/// Reads 1 s of DST frames near the end of a track of 2 minutes. The access list gives the place to start.
void BM_SacdSeekInDstTrack(benchmark::State& state) {
    constexpr dc::u32 kFrames = 9'000;
    dc::fs::test::SacdTestDisc d;
    d.dst = true;
    d.tracks = {dc::fs::test::SacdTestTrack{kFrames, "Two minutes", "", ""}};
    d.dst_frames.assign(kFrames, std::vector<u8>(4'000, 0x80));
    dc::fs::MemorySource src(dc::fs::test::build_sacd(d), 2048);
    const dc::fs::SacdDisc disc = dc::fs::read_sacd(src).value();
    for (auto _ : state) {
        auto frames = dc::fs::read_sacd_frames(src, disc, *disc.stereo, kFrames - 150, 75);
        benchmark::DoNotOptimize(frames.value().size());
    }
    state.SetItemsProcessed(state.iterations() * 75);
}
BENCHMARK(BM_SacdSeekInDstTrack);

#ifdef DC_PHOTO_CD_VECTORS

/// Reads the 16Base Image Pac of the clean-room vectors (3.4 MiB after gunzip).
std::vector<u8> sixteen_base_pac() {
    std::vector<u8> out;
    const std::string path = std::string(DC_PHOTO_CD_VECTORS) + "/IMG_B_16BASE.PCD.gz";
    gzFile file = gzopen(path.c_str(), "rb");
    if (file == nullptr) {
        return out;
    }
    std::vector<u8> part(1U << 16U);
    for (int got = gzread(file, part.data(), 1U << 16U); got > 0; got = gzread(file, part.data(), 1U << 16U)) {
        out.insert(out.end(), part.begin(), part.begin() + got);
    }
    gzclose(file);
    return out;
}

/// Decodes a Photo CD picture at 16Base (3072 x 2048): the Base planes, two Huffman levels and three
/// interpolations. Explore and Copy do this for each picture at full size.
void BM_PhotoCd16Base(benchmark::State& state) {
    const auto pac = sixteen_base_pac();
    for (auto _ : state) {
        auto planes = dc::fs::decode_image_pac(pac, dc::fs::PcdLevel::sixteen_base);
        benchmark::DoNotOptimize(planes.value().y.data());
    }
    state.SetItemsProcessed(state.iterations() * 3072 * 2048);
}
BENCHMARK(BM_PhotoCd16Base)->Unit(benchmark::kMillisecond);

/// Turns a Base picture (768 x 512) into RGB with Kodak's formula. The image browser does this for each preview.
void BM_PhotoCdBaseRgb(benchmark::State& state) {
    const auto planes = dc::fs::decode_image_pac(sixteen_base_pac(), dc::fs::PcdLevel::base).value();
    for (auto _ : state) {
        auto rgb = dc::fs::pcd_to_rgb(planes, dc::fs::PcdColor::kodak);
        benchmark::DoNotOptimize(rgb.rgb.data());
    }
    state.SetItemsProcessed(state.iterations() * 768 * 512);
}
BENCHMARK(BM_PhotoCdBaseRgb);

#endif

/// Gives a 16Base test picture: a gradient with a fine texture, as a scan has.
dc::fs::PcdRgb writer_picture() {
    dc::fs::PcdRgb p{3072, 2048, {}};
    p.rgb.resize(std::size_t{3072} * 2048 * 3);
    for (std::size_t i = 0; i < p.rgb.size(); ++i) {
        const std::size_t pixel = i / 3;
        const std::size_t x = pixel % 3072;
        const std::size_t y = pixel / 3072;
        p.rgb[i] = static_cast<u8>((x / 12 + y / 8 + (i % 3) * 40 + ((x ^ y) & 7)) & 0xFF);
    }
    return p;
}

/// Encodes a 16Base Image Pac from its PhotoYCC pyramid: the 4Base and 16Base residual coding. The
/// Photo CD writer does this for each picture of a new disc.
void BM_PhotoCdEncode16Base(benchmark::State& state) {
    const auto pyramid = dc::fs::make_pcd_pyramid(dc::fs::rgb_to_ycc(writer_picture())).value();
    for (auto _ : state) {
        auto pac = dc::fs::encode_image_pac(pyramid, {});
        benchmark::DoNotOptimize(pac.value().bytes.data());
    }
    state.SetItemsProcessed(state.iterations() * 3072 * 2048);
}
BENCHMARK(BM_PhotoCdEncode16Base)->Unit(benchmark::kMillisecond);

/// Makes a 16Base Image Pac from an RGB picture: the fit, the colour conversion, the pyramid and the encode.
void BM_PhotoCdMakePac(benchmark::State& state) {
    const auto picture = writer_picture();
    for (auto _ : state) {
        auto pac = dc::fs::make_image_pac(picture, {});
        benchmark::DoNotOptimize(pac.value().bytes.data());
    }
    state.SetItemsProcessed(state.iterations() * 3072 * 2048);
}
BENCHMARK(BM_PhotoCdMakePac)->Unit(benchmark::kMillisecond);

/// Encodes Mode 2 Form 1 sectors: the EDC and the P and Q parity. A Photo CD image of 650 MB has
/// about 330000 sectors.
void BM_CdSectorEncode(benchmark::State& state) {
    std::vector<u8> data(std::size_t{256} * dc::fs::kUserSectorBytes);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 31 + i / 2048);
    }
    dc::fs::MemorySink raw(dc::fs::kRawSectorBytes);
    dc::fs::Mode2Form1Sink sink(raw, 0, {255});
    for (auto _ : state) {
        auto ok = sink.write(0, data);
        benchmark::DoNotOptimize(ok.ok());
        benchmark::DoNotOptimize(raw.bytes().data());
    }
    state.SetItemsProcessed(state.iterations() * 256);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(data.size()));
}
BENCHMARK(BM_CdSectorEncode);

/// Encodes Mode 2 Form 2 sectors: only the EDC. A full Video CD has about 330000 sectors.
void BM_CdForm2Encode(benchmark::State& state) {
    std::array<u8, dc::fs::kForm2SectorBytes> user{};
    for (std::size_t i = 0; i < user.size(); ++i) {
        user[i] = static_cast<u8>(i * 31);
    }
    std::array<u8, dc::fs::kRawSectorBytes> raw{};
    u32 sector = 0;
    for (auto _ : state) {
        dc::fs::encode_mode2_form2_sector(sector++, {1, 1, 0x62, 0x0F}, user, raw);
        benchmark::DoNotOptimize(raw.data());
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(user.size()));
}
BENCHMARK(BM_CdForm2Encode);

/// Writes a FAT32 volume of 256 MiB with 1000 small files in 20 folders and one file of 32 MiB to a drive in
/// memory: the names, the FAT, the folders and the data.
void BM_Fat32Write(benchmark::State& state) {
    dc::fs::MemoryDrive drive(dc::u64{256} << 20);
    std::vector<dc::fs::FatNode> nodes;
    const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
        std::fill(out.begin(), out.end(), dc::u8{0x5A});
        return {};
    };
    for (int i = 0; i < 1000; ++i) {
        nodes.push_back(
            {"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt", false, 3000, {}, fill});
    }
    nodes.push_back({"sources/big.bin", false, dc::u64{32} << 20, {}, fill});
    for (auto _ : state) {
        auto report = dc::fs::write_fat32(drive, 0, drive.size(), nodes);
        if (!report.ok()) {
            state.SkipWithError("write_fat32 failed");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(state.iterations() * ((std::int64_t{32} << 20) + 1000 * 3000));
}
BENCHMARK(BM_Fat32Write)->Unit(benchmark::kMillisecond);

/// Gives a FAT32 volume of 128 MiB in memory with 1000 small files in 20 folders and one file of 32 MiB, made once.
const std::vector<dc::u8>& fat_bench_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        std::vector<dc::fs::FatNode> nodes;
        const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
            std::fill(out.begin(), out.end(), dc::u8{0x5A});
            return {};
        };
        for (int i = 0; i < 1000; ++i) {
            nodes.push_back({"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt",
                             false,
                             3000,
                             {},
                             fill});
        }
        nodes.push_back({"sources/big.bin", false, dc::u64{32} << 20, {}, fill});
        (void)dc::fs::write_fat32(drive, 0, drive.size(), nodes);
        return drive.bytes();
    }();
    return bytes;
}

/// Opens the FAT32 volume of fat_bench_volume() and walks all 1000 files and 21 folders: the boot sector, the long
/// names and the cluster chains of the folders.
void BM_FatOpenWalk(benchmark::State& state) {
    dc::fs::MemorySource source(fat_bench_volume(), 512);
    for (auto _ : state) {
        auto volume = dc::fs::open_fat(source);
        if (!volume.ok()) {
            state.SkipWithError("open_fat failed");
            break;
        }
        dc::usize count = 0;
        auto walked = volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++count;
            return true;
        });
        benchmark::DoNotOptimize(walked);
        benchmark::DoNotOptimize(count);
    }
}
BENCHMARK(BM_FatOpenWalk)->Unit(benchmark::kMillisecond);

/// Reads the file of 32 MiB of fat_bench_volume() in 64 KiB reads: the cluster chain and the copies.
void BM_FatRead(benchmark::State& state) {
    dc::fs::MemorySource source(fat_bench_volume(), 512);
    auto volume = dc::fs::open_fat(source);
    auto file = volume.ok() ? volume.value().find("/sources/big.bin") : dc::Result<dc::fs::Entry>(volume.error());
    if (!file.ok()) {
        state.SkipWithError("open_fat or find failed");
        return;
    }
    std::vector<dc::u8> buffer(64 * 1024);
    for (auto _ : state) {
        for (dc::u64 at = 0; at < file.value().size; at += buffer.size()) {
            auto n = volume.value().read(file.value(), at, buffer);
            benchmark::DoNotOptimize(n);
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(file.value().size));
}
BENCHMARK(BM_FatRead)->Unit(benchmark::kMillisecond);

/// Plans the secure erase of a folder of 50 files and of the file of 32 MiB of fat_bench_volume(): the walk, the
/// cluster chains and the changed FAT sectors.
void BM_FatErasePlan(benchmark::State& state) {
    dc::fs::MemorySource source(fat_bench_volume(), 512);
    auto volume = dc::fs::open_fat(source);
    if (!volume.ok()) {
        state.SkipWithError("open_fat failed");
        return;
    }
    for (auto _ : state) {
        auto folder = volume.value().erase_plan("/folder 7");
        auto big = volume.value().erase_plan("/sources/big.bin");
        if (!folder.ok() || !big.ok()) {
            state.SkipWithError("erase_plan failed");
            break;
        }
        benchmark::DoNotOptimize(folder);
        benchmark::DoNotOptimize(big);
    }
}
BENCHMARK(BM_FatErasePlan)->Unit(benchmark::kMillisecond);

/// Gives a FAT32 volume of 128 MiB: a file of 64 MiB at the start that is erased (its clusters are free), then 1000
/// files of 3000 bytes in 20 folders and a file of 32 MiB after it.
const std::vector<dc::u8>& fat_resize_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
            std::fill(out.begin(), out.end(), dc::u8{0x5A});
            return {};
        };
        std::vector<dc::fs::FatNode> nodes{{"filler.bin", false, dc::u64{64} << 20, {}, fill}};
        for (int i = 0; i < 1000; ++i) {
            nodes.push_back({"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt",
                             false,
                             3000,
                             {},
                             fill});
        }
        nodes.push_back({"sources/big.bin", false, dc::u64{32} << 20, {}, fill});
        (void)dc::fs::write_fat32(drive, 0, drive.size(), nodes);
        dc::fs::MemorySource source(drive.bytes(), 512);
        auto volume = dc::fs::open_fat(source);
        if (volume.ok()) {
            if (auto plan = volume.value().erase_plan("/filler.bin"); plan.ok()) {
                for (const auto& p : plan.value().remove) {
                    std::copy(p.bytes.begin(), p.bytes.end(),
                              drive.bytes().begin() + static_cast<std::ptrdiff_t>(p.offset));
                }
            }
        }
        return drive.bytes();
    }();
    return bytes;
}

/// Shrinks the volume of fat_resize_volume() from 128 MiB to 72 MiB: the plan of the moves, the copy of about 35 MiB
/// of clusters, the new FAT and the change of the first cluster of 1021 directory entries.
void BM_FatShrink(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        drive.bytes() = fat_resize_volume();
        state.ResumeTiming();
        auto r = dc::fs::resize_volume(drive, 0, dc::u64{128} << 20, dc::u64{72} << 20);
        if (!r.ok()) {
            state.SkipWithError(r.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(r);
    }
}
BENCHMARK(BM_FatShrink)->Unit(benchmark::kMillisecond);

/// Grows the FAT32 volume of fat_bench_volume() (made for 64 MiB) to 128 MiB: a larger FAT moves the data area of
/// about 35 MiB.
void BM_FatGrowWithLargerFat(benchmark::State& state) {
    static const std::vector<dc::u8> base = [] {
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
            std::fill(out.begin(), out.end(), dc::u8{0x5A});
            return {};
        };
        std::vector<dc::fs::FatNode> nodes{{"sources/big.bin", false, dc::u64{32} << 20, {}, fill}};
        dc::fs::Fat32Options options;
        options.cluster_bytes = 512;
        (void)dc::fs::write_fat32(drive, 0, dc::u64{64} << 20, nodes, options);
        return drive.bytes();
    }();
    for (auto _ : state) {
        state.PauseTiming();
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        drive.bytes() = base;
        state.ResumeTiming();
        auto r = dc::fs::resize_volume(drive, 0, dc::u64{64} << 20, dc::u64{128} << 20);
        if (!r.ok()) {
            state.SkipWithError(r.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(r);
    }
}
BENCHMARK(BM_FatGrowWithLargerFat)->Unit(benchmark::kMillisecond);

/// Runs a shell command for the set-up of a benchmark (mkfs.ext4, debugfs, mkfs.hfsplus), and tells if it ended
/// with status 0.
bool bench_shell(const std::string& command) {
    return std::system(command.c_str()) == 0;  // NOLINT(concurrency-mt-unsafe,cert-env33-c): set-up only.
}

/// Reads a whole file for the set-up of a benchmark.
std::vector<u8> bench_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    std::vector<u8> out(static_cast<usize>(std::max<std::streamoff>(in.tellg(), 0)));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return out;
}

/// Gives a 64 MiB ext4 volume of mkfs.ext4 with 24 files of 1 MiB in its last groups (debugfs fills the first
/// blocks for a moment), or nothing when e2fsprogs are not installed.
const std::vector<u8>& ext_resize_volume() {
    static const std::vector<u8> bytes = [] {
        const auto dir = std::filesystem::temp_directory_path() / "dc_ext_resize_bench";
        const std::string d = dir.string();
        if (!bench_shell("rm -rf '" + d + "' && mkdir -p '" + d + "' && head -c 1048576 /dev/urandom > '" + d +
                         "/f' && mkfs.ext4 -q -F -N 2048 '" + d + "/img' 64M >/dev/null 2>&1")) {
            return std::vector<u8>{};
        }
        std::ofstream cmds(dir / "cmds");
        cmds << "seti <12> 1200\nsetb 1 12000\nmkdir late\n";
        for (int i = 0; i < 24; ++i) {
            cmds << "write " << d << "/f late/f" << i << "\n";
        }
        cmds << "freei <12> 1200\nfreeb 1 12000\n";
        cmds.close();
        if (!bench_shell("debugfs -w -f '" + d + "/cmds' '" + d + "/img' >/dev/null 2>&1") ||
            !bench_shell("e2fsck -fy '" + d + "/img' >/dev/null 2>&1; e2fsck -fn '" + d + "/img' >/dev/null 2>&1")) {
            return std::vector<u8>{};
        }
        return bench_file(dir / "img");
    }();
    return bytes;
}

/// Gives a 64 MiB HFS+ volume of mkfs.hfsplus with 8 files of 1 to 3 MiB near the end, or nothing when hfsprogs are
/// not installed.
const std::vector<u8>& hfsplus_resize_volume() {
    static const std::vector<u8> bytes = [] {
        const auto dir = std::filesystem::temp_directory_path() / "dc_hfsplus_resize_bench";
        const std::string d = dir.string();
        if (!bench_shell("rm -rf '" + d + "' && mkdir -p '" + d + "' && truncate -s 64M '" + d +
                         "/img' && mkfs.hfsplus -J '" + d + "/img' >/dev/null 2>&1")) {
            return std::vector<u8>{};
        }
        auto image = bench_file(dir / "img");
        std::vector<std::vector<u8>> files;
        for (u8 i = 0; i < 8; ++i) {
            files.emplace_back(static_cast<usize>(1048576 + 262144 * usize{i}), static_cast<u8>(i + 1));
        }
        if (!dc::fs::test::add_hfsplus_files(image, files)) {
            return std::vector<u8>{};
        }
        return image;
    }();
    return bytes;
}

/// Shrinks a volume of a mkfs tool to its smallest size: the plan of the moves, the copy of the blocks and the
/// change of the references (ext: inodes, extent trees and group descriptors; HFS+: catalog and extent records).
void shrink_to_min(benchmark::State& state, const std::vector<u8>& image, const char* missing) {
    if (image.empty()) {
        state.SkipWithMessage(missing);
        return;
    }
    dc::fs::MemoryDrive probe(image.size());
    probe.bytes() = image;
    const auto limits = dc::fs::volume_resize_limits(probe, 0, image.size());
    if (!limits.ok()) {
        state.SkipWithError(limits.error().message.c_str());
        return;
    }
    for (auto _ : state) {
        state.PauseTiming();
        dc::fs::MemoryDrive drive(image.size());
        drive.bytes() = image;
        state.ResumeTiming();
        auto r = dc::fs::resize_volume(drive, 0, image.size(), limits.value().min_bytes);
        if (!r.ok()) {
            state.SkipWithError(r.error().message.c_str());
            break;
        }
        benchmark::DoNotOptimize(r);
    }
}

/// Shrinks the ext4 volume of ext_resize_volume() to its smallest size: about 24 MiB of blocks and 26 inodes move.
void BM_ExtShrink(benchmark::State& state) {
    shrink_to_min(state, ext_resize_volume(), "mkfs.ext4 or debugfs is not installed");
}
BENCHMARK(BM_ExtShrink)->Unit(benchmark::kMillisecond);

/// Shrinks the HFS+ volume of hfsplus_resize_volume() to its smallest size: about 15 MiB of blocks move.
void BM_HfsPlusShrink(benchmark::State& state) {
    shrink_to_min(state, hfsplus_resize_volume(), "mkfs.hfsplus is not installed");
}
BENCHMARK(BM_HfsPlusShrink)->Unit(benchmark::kMillisecond);

/// Makes a 1.44 MB floppy image and fills it with 200 files of 6 KiB in 10 folders, with long names: the
/// allocation in the FAT, the short name tails and the growth of the folders.
void BM_FatImageFill(benchmark::State& state) {
    const auto* format = dc::fs::find_floppy_format(1474560);
    if (format == nullptr) {
        state.SkipWithError("no 1.44 MB format");
        return;
    }
    std::vector<dc::u8> data(6 * 1024, 0x5A);
    std::vector<std::string> folders;
    std::vector<std::string> files;
    for (int folder = 0; folder < 10; ++folder) {
        folders.push_back("/Folder number " + std::to_string(folder));
        for (int file = 0; file < 20; ++file) {
            files.push_back(folders.back() + "/Sample with a long name " + std::to_string(file) + ".wav");
        }
    }
    for (auto _ : state) {
        auto bytes = dc::fs::make_floppy_image(*format);
        auto image =
            bytes.ok() ? dc::fs::FatImage::open(std::move(bytes).value()) : dc::Result<dc::fs::FatImage>(bytes.error());
        if (!image.ok()) {
            state.SkipWithError("make_floppy_image or open failed");
            return;
        }
        for (const auto& folder : folders) {
            if (!image.value().make_folder(folder).ok()) {
                state.SkipWithError("make_folder failed");
                return;
            }
        }
        for (const auto& file : files) {
            if (!image.value().add_file(file, data).ok()) {
                state.SkipWithError("add_file failed");
                return;
            }
        }
        benchmark::DoNotOptimize(image.value().bytes().data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(files.size() * data.size()));
}
BENCHMARK(BM_FatImageFill)->Unit(benchmark::kMillisecond);

/// Formats a 128 MiB drive in memory (FAT32 for an argument of 0, exFAT for 1, NTFS for 2) and writes, through the
/// VolumeWriter of a USB drive, 20 folders of 25 files of 64 KiB with long names and one file of 32 MiB: the
/// allocation, the entry sets, the growth of the folders and the data runs.
void BM_VolumeWriterFill(benchmark::State& state) {
    const auto kind = state.range(0) == 0   ? dc::fs::VolumeKind::fat32
                      : state.range(0) == 1 ? dc::fs::VolumeKind::exfat
                                            : dc::fs::VolumeKind::ntfs;
    std::vector<dc::u8> small(64 * 1024, 0x3C);
    std::vector<dc::u8> large(32 << 20, 0xA7);
    for (auto _ : state) {
        state.PauseTiming();
        dc::fs::MemoryDrive drive(128 << 20);
        dc::fs::FormatOptions options;
        options.kind = kind;
        if (!dc::fs::format_volume(drive, 0, drive.size(), options).ok()) {
            state.SkipWithError("format_volume failed");
            return;
        }
        state.ResumeTiming();
        auto writer = dc::fs::open_volume_writer(drive, 0, drive.size());
        if (!writer.ok()) {
            state.SkipWithError("open_volume_writer failed");
            return;
        }
        dc::fs::VolumeWriter& w = *writer.value();
        for (int folder = 0; folder < 20; ++folder) {
            const std::string path = "/Crate number " + std::to_string(folder);
            if (!w.make_folder(path).ok()) {
                state.SkipWithError("make_folder failed");
                return;
            }
            for (int file = 0; file < 25; ++file) {
                if (!w.add_file(path + "/Track with a long name " + std::to_string(file) + ".wav", small).ok()) {
                    state.SkipWithError("add_file failed");
                    return;
                }
            }
        }
        if (!w.add_file("/Mix.wav", large).ok()) {
            state.SkipWithError("add_file of the large file failed");
            return;
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(500 * small.size() + large.size()));
}
BENCHMARK(BM_VolumeWriterFill)->Arg(0)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Gives the FAT32 volume of fat_bench_volume() after a delete of the 1000 small files, made once: E5h in the
/// first byte of their records, and 0 in the FAT entries of their clusters. Their data is not one byte value, so the
/// scan reads all of it.
const std::vector<dc::u8>& fat_deleted_volume() {
    static const std::vector<dc::u8> bytes = [] {
        std::vector<dc::u8> b = fat_bench_volume();
        dc::fs::MemorySource source(b, 512);
        auto volume = dc::fs::open_fat(source);
        if (!volume.ok()) {
            return b;
        }
        const auto le = [&](dc::usize at, int n) {
            dc::u32 v = 0;
            for (int i = n - 1; i >= 0; --i) {
                v = (v << 8U) | b[at + static_cast<dc::usize>(i)];
            }
            return v;
        };
        const dc::u64 fat_at = static_cast<dc::u64>(le(14, 2)) * 512;
        const dc::u64 fat_bytes = static_cast<dc::u64>(le(36, 4)) * 512;
        const dc::u32 fats = b[16];
        const dc::u32 cluster_bytes = volume.value().info().cluster_bytes;
        std::vector<dc::fs::Extent> folders;
        std::vector<dc::fs::Extent> files;
        (void)volume.value().walk([&](const std::string& path, const dc::fs::Entry& e) {
            if (path.rfind("/folder ", 0) != 0) {
                return true;
            }
            auto ranges = volume.value().extents(e);
            if (ranges.ok()) {
                auto& to = e.folder ? folders : files;
                to.insert(to.end(), ranges.value().begin(), ranges.value().end());
            }
            return true;
        });
        // The first cluster of the data region follows the FATs.
        const dc::u64 data_at = fat_at + fats * fat_bytes;
        for (const auto& r : files) {
            for (dc::u64 at = r.block; at < r.block + r.length; at += cluster_bytes) {
                for (dc::usize i = 0; i < cluster_bytes && at + i < b.size(); ++i) {
                    b[static_cast<dc::usize>(at + i)] = static_cast<dc::u8>((at + i) * 2654435761U >> 24U);
                }
                const dc::u64 cluster = (at - data_at) / cluster_bytes + 2;
                for (dc::u32 f = 0; f < fats; ++f) {
                    std::fill_n(b.begin() + static_cast<std::ptrdiff_t>(fat_at + f * fat_bytes + cluster * 4), 4,
                                dc::u8{0});
                }
            }
        }
        for (const auto& r : folders) {
            for (dc::u64 at = r.block; at + 32 <= r.block + r.length; at += 32) {
                const auto i = static_cast<dc::usize>(at);
                if (b[i] != 0x00 && b[i] != '.') {
                    b[i] = 0xE5;
                }
            }
        }
        return b;
    }();
    return bytes;
}

/// Finds the 1000 deleted files of fat_deleted_volume() with FatVolume::deleted(): the deleted records, the long
/// names, the free clusters and the check of the data.
void BM_FatDeletedScan(benchmark::State& state) {
    dc::fs::MemorySource source(fat_deleted_volume(), 512);
    auto volume = dc::fs::open_fat(source);
    if (!volume.ok()) {
        state.SkipWithError("open_fat failed");
        return;
    }
    dc::usize count = 0;
    for (auto _ : state) {
        auto items = volume.value().deleted();
        if (!items.ok()) {
            state.SkipWithError("deleted failed");
            break;
        }
        count = items.value().size();
        benchmark::DoNotOptimize(items);
    }
    state.counters["files"] = static_cast<double>(count);
}
BENCHMARK(BM_FatDeletedScan)->Unit(benchmark::kMillisecond);

/// Writes an NTFS volume of 256 MiB with the files of BM_Fat32Write and one folder of 2000 files to a drive in
/// memory: the MFT records, the indexes (with INDX blocks), the system files and the data.
void BM_NtfsWrite(benchmark::State& state) {
    dc::fs::MemoryDrive drive(dc::u64{256} << 20);
    std::vector<dc::fs::FatNode> nodes;
    const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
        std::fill(out.begin(), out.end(), dc::u8{0x5A});
        return {};
    };
    for (int i = 0; i < 1000; ++i) {
        nodes.push_back(
            {"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt", false, 3000, {}, fill});
    }
    for (int i = 0; i < 2000; ++i) {
        nodes.push_back({"many/entry " + std::to_string(i) + ".dat", false, 100, {}, fill});
    }
    nodes.push_back({"sources/big.bin", false, dc::u64{32} << 20, {}, fill});
    for (auto _ : state) {
        auto report = dc::fs::write_ntfs(drive, 0, drive.size(), nodes);
        if (!report.ok()) {
            state.SkipWithError("write_ntfs failed");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(state.iterations() * ((std::int64_t{32} << 20) + 1000 * 3000 + 2000 * 100));
}
BENCHMARK(BM_NtfsWrite)->Unit(benchmark::kMillisecond);

/// Gives an NTFS volume of 96 MiB in memory with 1000 small files in 20 folders and one file of 32 MiB, made once.
const std::vector<dc::u8>& ntfs_bench_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::MemoryDrive drive(dc::u64{96} << 20);
        std::vector<dc::fs::FatNode> nodes;
        const auto fill = [](dc::u64 /*offset*/, std::span<dc::u8> out) -> dc::Result<void> {
            std::fill(out.begin(), out.end(), dc::u8{0x5A});
            return {};
        };
        for (int i = 0; i < 1000; ++i) {
            nodes.push_back({"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt",
                             false,
                             3000,
                             {},
                             fill});
        }
        nodes.push_back({"sources/big.bin", false, dc::u64{32} << 20, {}, fill});
        (void)dc::fs::write_ntfs(drive, 0, drive.size(), nodes);
        return drive.bytes();
    }();
    return bytes;
}

/// Opens the NTFS volume of ntfs_bench_volume() and walks all 1000 files and 21 folders: the MFT records, the
/// $I30 indexes with their INDX blocks, and the record of each file for its size.
void BM_NtfsOpenWalk(benchmark::State& state) {
    dc::fs::MemorySource source(ntfs_bench_volume(), 512);
    for (auto _ : state) {
        auto volume = dc::fs::open_ntfs(source);
        if (!volume.ok()) {
            state.SkipWithError("open_ntfs failed");
            break;
        }
        dc::usize count = 0;
        auto walked = volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++count;
            return true;
        });
        benchmark::DoNotOptimize(walked);
        benchmark::DoNotOptimize(count);
    }
}
BENCHMARK(BM_NtfsOpenWalk)->Unit(benchmark::kMillisecond);

/// Reads the file of 32 MiB of ntfs_bench_volume() in 64 KiB reads: the run lookup and the copies.
void BM_NtfsRead(benchmark::State& state) {
    dc::fs::MemorySource source(ntfs_bench_volume(), 512);
    auto volume = dc::fs::open_ntfs(source);
    auto file = volume.ok() ? volume.value().find("/sources/big.bin") : dc::Result<dc::fs::Entry>(volume.error());
    if (!file.ok()) {
        state.SkipWithError("open_ntfs or find failed");
        return;
    }
    std::vector<dc::u8> buffer(64 * 1024);
    for (auto _ : state) {
        for (dc::u64 at = 0; at < file.value().size; at += buffer.size()) {
            auto n = volume.value().read(file.value(), at, buffer);
            benchmark::DoNotOptimize(n);
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(file.value().size));
}
BENCHMARK(BM_NtfsRead)->Unit(benchmark::kMillisecond);

/// Checks the NTFS volume of ntfs_bench_volume() with check_ntfs(): each MFT record, the run lists, the $I30 index of
/// each folder, the names, $MFTMirr and the comparison of the runs with $Bitmap.
void BM_NtfsCheck(benchmark::State& state) {
    dc::fs::MemorySource source(ntfs_bench_volume(), 512);
    for (auto _ : state) {
        auto report = dc::fs::check_ntfs(source);
        if (!report.ok() || !report.value().clean()) {
            state.SkipWithError("check_ntfs failed or found a problem");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}
BENCHMARK(BM_NtfsCheck)->Unit(benchmark::kMillisecond);

/// Checks the FAT32 volume of fat_bench_volume() with check_fat(): the boot sector, FSInfo, both FATs, the 21
/// folders with their long names and the chain of each of the 1001 files, then the clusters against the FAT.
void BM_FatCheck(benchmark::State& state) {
    dc::fs::MemorySource source(fat_bench_volume(), 512);
    for (auto _ : state) {
        auto report = dc::fs::check_fat(source);
        if (!report.ok() || !report.value().clean()) {
            state.SkipWithError("check_fat failed or found a problem");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}
BENCHMARK(BM_FatCheck)->Unit(benchmark::kMillisecond);

/// Gives an exFAT volume of 128 MiB in memory with 1000 small files in 20 folders and one file of 32 MiB, made once
/// with format_volume() and the volume writer. The volume of the reader benchmarks has no allocation bitmap or
/// up-case table, so the check cannot use it.
const std::vector<dc::u8>& exfat_check_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::MemoryDrive drive(dc::u64{128} << 20);
        dc::fs::FormatOptions options;
        options.kind = dc::fs::VolumeKind::exfat;
        (void)dc::fs::format_volume(drive, 0, drive.size(), options);
        auto writer = dc::fs::open_volume_writer(drive, 0, drive.size());
        if (writer.ok()) {
            auto& w = *writer.value();
            const std::vector<dc::u8> small(3000, 0x5A);
            for (int i = 0; i < 20; ++i) {
                (void)w.make_folder("/folder " + std::to_string(i));
            }
            (void)w.make_folder("/sources");
            for (int i = 0; i < 1000; ++i) {
                (void)w.add_file("/folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt",
                                 small);
            }
            (void)w.add_file("/sources/big.bin", std::vector<dc::u8>(dc::usize{32} << 20U, 0x5A));
            (void)w.flush();
        }
        return drive.bytes();
    }();
    return bytes;
}

/// Checks the exFAT volume of exfat_check_volume() with check_exfat(): both boot regions, the FAT, the allocation
/// bitmap, the up-case table, the 1022 entry sets (set checksum and name hash) and the clusters against the bitmap.
void BM_ExfatCheck(benchmark::State& state) {
    dc::fs::MemorySource source(exfat_check_volume(), 512);
    for (auto _ : state) {
        auto report = dc::fs::check_exfat(source);
        if (!report.ok() || !report.value().clean() || report.value().stats.files < 1001) {
            state.SkipWithError("check_exfat failed or found a problem");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}
BENCHMARK(BM_ExfatCheck)->Unit(benchmark::kMillisecond);

/// Repairs a copy of a volume with damage on a memory drive with repair_volume(); the copy is not timed.
void repair_bench(benchmark::State& state, const std::vector<dc::u8>& good,
                  const std::function<void(std::vector<dc::u8>&)>& damage) {
    std::vector<dc::u8> bad = good;
    damage(bad);
    for (auto _ : state) {
        state.PauseTiming();
        dc::fs::MemoryDrive drive(bad.size());
        std::copy(bad.begin(), bad.end(), drive.bytes().begin());
        state.ResumeTiming();
        auto report = dc::fs::repair_volume(drive, 0, drive.size());
        if (!report.ok() || !report.value().repaired() || report.value().actions.empty()) {
            state.SkipWithError("repair_volume failed or did not repair the volume");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}

/// Repairs the FAT32 volume of fat_bench_volume() with a second FAT of zeros: the repair writes all of FAT 1 to
/// FAT 2, then checks the volume again (two passes of the checker in the repair mode and one check).
void BM_FatRepair(benchmark::State& state) {
    repair_bench(state, fat_bench_volume(), [](std::vector<dc::u8>& b) {
        const dc::usize sector = dc::usize{b[11]} | (dc::usize{b[12]} << 8U);
        const dc::usize fat = (dc::usize{b[14]} | (dc::usize{b[15]} << 8U)) * sector;
        const dc::usize fat_bytes =
            (dc::usize{b[36]} | (dc::usize{b[37]} << 8U) | (dc::usize{b[38]} << 16U) | (dc::usize{b[39]} << 24U)) *
            sector;
        std::fill(b.begin() + static_cast<std::ptrdiff_t>(fat + fat_bytes),
                  b.begin() + static_cast<std::ptrdiff_t>(fat + 2 * fat_bytes), dc::u8{0});
    });
}
BENCHMARK(BM_FatRepair)->Unit(benchmark::kMillisecond);

/// Repairs the NTFS volume of ntfs_bench_volume() with a damaged signature in each third MFT record of its files: the
/// repair writes the headers again, or frees the records and removes their names from the indexes of the folders.
void BM_NtfsRepair(benchmark::State& state) {
    repair_bench(state, ntfs_bench_volume(), [](std::vector<dc::u8>& b) {
        constexpr dc::usize kRecord = 1024;  // format_ntfs() uses MFT records of 1024 bytes.
        const dc::usize cluster = (dc::usize{b[11]} | (dc::usize{b[12]} << 8U)) * b[13];
        const dc::usize mft =
            (dc::usize{b[48]} | (dc::usize{b[49]} << 8U) | (dc::usize{b[50]} << 16U) | (dc::usize{b[51]} << 24U)) *
            cluster;
        for (dc::usize n = 60; b[mft + n * kRecord] == 'F'; n += 3) {
            b[mft + n * kRecord] = 'X';
        }
    });
}
BENCHMARK(BM_NtfsRepair)->Unit(benchmark::kMillisecond);

/// Repairs the exFAT volume of exfat_check_volume() with an allocation bitmap of zeros: each cluster in use is a
/// finding, and the repair writes the bitmap again.
void BM_ExfatRepair(benchmark::State& state) {
    repair_bench(state, exfat_check_volume(), [](std::vector<dc::u8>& b) {
        const dc::usize sector = dc::usize{1} << b[108];
        const dc::usize cluster = sector << b[109];
        const dc::usize heap =
            (dc::usize{b[88]} | (dc::usize{b[89]} << 8U) | (dc::usize{b[90]} << 16U) | (dc::usize{b[91]} << 24U)) *
            sector;
        const dc::usize root_cluster =
            dc::usize{b[96]} | (dc::usize{b[97]} << 8U) | (dc::usize{b[98]} << 16U) | (dc::usize{b[99]} << 24U);
        const dc::usize root = heap + (root_cluster - 2) * cluster;
        for (dc::usize at = root; at < root + cluster; at += 32) {
            if (b[at] == 0x81) {
                const dc::usize first = dc::usize{b[at + 20]} | (dc::usize{b[at + 21]} << 8U) |
                                        (dc::usize{b[at + 22]} << 16U) | (dc::usize{b[at + 23]} << 24U);
                const dc::usize length =
                    dc::usize{b[at + 24]} | (dc::usize{b[at + 25]} << 8U) | (dc::usize{b[at + 26]} << 16U);
                const auto start = b.begin() + static_cast<std::ptrdiff_t>(heap + (first - 2) * cluster);
                std::fill(start, start + static_cast<std::ptrdiff_t>(length), dc::u8{0});
            }
        }
    });
}
BENCHMARK(BM_ExfatRepair)->Unit(benchmark::kMillisecond);

/// Gives a 128 MiB ext4 volume of mkfs.ext4 -d with 30 folders of 100 small files and 8 files of 1 MiB, or nothing
/// when e2fsprogs are not installed.
const std::vector<u8>& ext_check_volume() {
    static const std::vector<u8> bytes = [] {
        const auto dir = std::filesystem::temp_directory_path() / "dc_ext_check_bench";
        const std::string d = dir.string();
        if (!bench_shell("rm -rf '" + d + "' && mkdir -p '" + d + "/tree' && cd '" + d +
                         "/tree' && for f in $(seq 1 30); do mkdir \"folder $f\"; for i in $(seq 1 100); do echo $i > "
                         "\"folder $f/file number $i.txt\"; done; done && for i in $(seq 1 8); do head -c 1048576 "
                         "/dev/urandom > big$i.bin; done && mkfs.ext4 -q -F -d '" +
                         d + "/tree' '" + d + "/img' 128M >/dev/null 2>&1")) {
            return std::vector<u8>{};
        }
        return bench_file(dir / "img");
    }();
    return bytes;
}

/// Checks the ext4 volume of ext_check_volume() with check_ext(): the superblock, the group descriptors, the
/// bitmaps, the 3008 inodes with their extent trees, the 31 folders, the link counts and the blocks against the
/// bitmap.
void BM_ExtCheck(benchmark::State& state) {
    const auto& image = ext_check_volume();
    if (image.empty()) {
        state.SkipWithMessage("mkfs.ext4 is not installed");
        return;
    }
    dc::fs::MemorySource source(image, 512);
    for (auto _ : state) {
        auto report = dc::fs::check_ext(source);
        if (!report.ok() || !report.value().clean() || report.value().stats.files != 3008) {
            state.SkipWithError("check_ext failed or found a problem");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
}
BENCHMARK(BM_ExtCheck)->Unit(benchmark::kMillisecond);

/// Repairs the ext4 volume of ext_check_volume() with a block bitmap of zeros in group 0: each run of blocks in use
/// is a finding, and the repair writes the bitmap, its checksum and the free counts again.
void BM_ExtRepair(benchmark::State& state) {
    const auto& image = ext_check_volume();
    if (image.empty()) {
        state.SkipWithMessage("mkfs.ext4 is not installed");
        return;
    }
    repair_bench(state, image, [](std::vector<dc::u8>& b) {
        constexpr dc::usize kBlock = 4096;  // mkfs.ext4 uses blocks of 4096 bytes for 128 MiB.
        const dc::usize bitmap = dc::usize{b[kBlock]} | (dc::usize{b[kBlock + 1]} << 8U) |
                                 (dc::usize{b[kBlock + 2]} << 16U) | (dc::usize{b[kBlock + 3]} << 24U);
        const auto start = b.begin() + static_cast<std::ptrdiff_t>(bitmap * kBlock);
        std::fill(start, start + static_cast<std::ptrdiff_t>(kBlock), dc::u8{0});
    });
}
BENCHMARK(BM_ExtRepair)->Unit(benchmark::kMillisecond);

/// Repairs the HFS+ volume of hfsplus_check_volume() with a wrong count of leaf records in the header node of the
/// catalog: the repair writes the catalog B-tree again from its 2000 leaf records and more, then checks the volume
/// again.
void BM_HfsPlusRepair(benchmark::State& state) {
    repair_bench(state, hfsplus_check_volume(), [](std::vector<dc::u8>& b) {
        const auto be32 = [&](dc::usize at) {
            return (dc::u32{b[at]} << 24U) | (dc::u32{b[at + 1]} << 16U) | (dc::u32{b[at + 2]} << 8U) | b[at + 3];
        };
        const dc::usize catalog = dc::usize{be32(1024 + 272 + 16)} * be32(1024 + 40);
        b[catalog + 14 + 9] ^= 0x01;  // The low byte of the count of leaf records.
    });
}
BENCHMARK(BM_HfsPlusRepair)->Unit(benchmark::kMillisecond);

/// Adds one million extents in a random order to an ExtentLedger, sorts them and finds the overlaps: the cluster
/// ledger of the consistency checks on a volume with one million file fragments.
void BM_ExtentLedger(benchmark::State& state) {
    std::vector<std::pair<dc::u64, dc::u64>> extents;
    dc::u64 at = 0;
    for (dc::u64 i = 0; i < 1'000'000; ++i) {
        const dc::u64 length = 1 + (i * 2654435761U >> 20U) % 64;
        extents.emplace_back(at, length);
        at += length + (i % 3);
    }
    for (dc::usize i = extents.size() - 1; i > 0; --i) {
        std::swap(extents[i], extents[(i * 40503U) % (i + 1)]);
    }
    for (auto _ : state) {
        dc::fs::detail::ExtentLedger ledger;
        for (dc::usize i = 0; i < extents.size(); ++i) {
            ledger.add(extents[i].first, extents[i].second, i);
        }
        ledger.finish();
        dc::u64 shared = 0;
        ledger.overlaps([&](dc::u64, dc::u64, dc::u64, dc::u64 count) { shared += count; });
        benchmark::DoNotOptimize(shared);
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(extents.size()));
}
BENCHMARK(BM_ExtentLedger)->Unit(benchmark::kMillisecond);

/// Finds the runs of clear bits in the bitmap of a volume of 2^28 clusters (1 TiB of 4 KiB clusters) that is mostly
/// full: the comparison of the used ranges with the allocation bitmap.
void BM_BitmapRuns(benchmark::State& state) {
    constexpr dc::u64 kBits = dc::u64{1} << 28U;
    std::vector<dc::u8> bitmap(kBits / 8, 0xFF);
    for (dc::usize i = 0; i < bitmap.size(); i += 4099) {
        bitmap[i] = 0x0F;
    }
    for (auto _ : state) {
        dc::u64 clear = 0;
        dc::fs::detail::for_each_bit_run(bitmap, 0, kBits, false, [&](dc::u64, dc::u64 n) { clear += n; });
        benchmark::DoNotOptimize(clear);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bitmap.size()));
}
BENCHMARK(BM_BitmapRuns)->Unit(benchmark::kMillisecond);

/// Gives an NTFS volume of 64 MiB in memory, made once, with 1000 deleted files of 3000 bytes in 20 folders: the
/// in-use flags of their MFT records and the bits of their clusters in $Bitmap are clear. The writer puts $MFT and
/// $Bitmap in one run each.
const std::vector<dc::u8>& ntfs_deleted_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::MemoryDrive drive(dc::u64{64} << 20);
        std::vector<dc::fs::FatNode> nodes;
        const auto fill = [](dc::u64 offset, std::span<dc::u8> out) -> dc::Result<void> {
            for (dc::usize i = 0; i < out.size(); ++i) {
                out[i] = static_cast<dc::u8>((offset + i) * 2654435761U >> 24U);
            }
            return {};
        };
        for (int i = 0; i < 1000; ++i) {
            nodes.push_back({"folder " + std::to_string(i % 20) + "/file number " + std::to_string(i) + ".txt",
                             false,
                             3000,
                             {},
                             fill});
        }
        (void)dc::fs::write_ntfs(drive, 0, drive.size(), nodes);
        std::vector<dc::u8> b = drive.bytes();
        dc::fs::MemorySource source(b, 512);
        auto volume = dc::fs::open_ntfs(source);
        if (!volume.ok()) {
            return b;
        }
        auto& v = volume.value();
        auto bitmap = v.data_stream(6);
        if (!bitmap.ok() || bitmap.value().runs.empty()) {
            return b;
        }
        const dc::u64 bitmap_at = bitmap.value().runs[0].lcn * v.info().cluster_bytes;
        dc::u64 mft_lcn = 0;
        for (int i = 7; i >= 0; --i) {
            mft_lcn = (mft_lcn << 8U) | b[static_cast<dc::usize>(0x30 + i)];
        }
        std::vector<dc::u64> records;
        (void)v.walk([&](const std::string&, const dc::fs::Entry& e) {
            if (!e.folder) {
                records.push_back(e.id);
            }
            return true;
        });
        for (const dc::u64 record : records) {
            auto stream = v.data_stream(record);
            if (stream.ok()) {
                for (const auto& run : stream.value().runs) {
                    for (dc::u64 c = run.lcn; c < run.lcn + run.length; ++c) {
                        b[static_cast<dc::usize>(bitmap_at + c / 8)] &= static_cast<dc::u8>(~(1U << (c % 8)));
                    }
                }
            }
            b[static_cast<dc::usize>(mft_lcn * v.info().cluster_bytes + record * v.info().record_bytes + 0x16)] &= 0xFE;
        }
        return b;
    }();
    return bytes;
}

/// Finds the 1000 deleted files of ntfs_deleted_volume() with NtfsVolume::deleted(): the MFT records, $Bitmap, the
/// paths of the parent folders and the check of the data.
void BM_NtfsDeletedScan(benchmark::State& state) {
    dc::fs::MemorySource source(ntfs_deleted_volume(), 512);
    auto volume = dc::fs::open_ntfs(source);
    if (!volume.ok()) {
        state.SkipWithError("open_ntfs failed");
        return;
    }
    dc::usize count = 0;
    for (auto _ : state) {
        auto items = volume.value().deleted();
        if (!items.ok()) {
            state.SkipWithError("deleted failed");
            break;
        }
        count = items.value().size();
        benchmark::DoNotOptimize(items);
    }
    state.counters["files"] = static_cast<double>(count);
}
BENCHMARK(BM_NtfsDeletedScan)->Unit(benchmark::kMillisecond);

/// Searches 64 MiB of random bytes for lost files: a JPEG-like file of 64 KiB (markers, then entropy-coded data
/// that the search must read to its end) at the start of each MiB, and random sectors in between.
void BM_LostFileSearch(benchmark::State& state) {
    static const std::vector<dc::u8> bytes = [] {
        std::vector<dc::u8> b(dc::usize{64} << 20);
        dc::u32 x = 1;
        for (auto& v : b) {
            x = x * 1664525U + 1013904223U;
            v = static_cast<dc::u8>((x >> 24U) % 0xFE);
        }
        for (dc::usize at = 0; at < b.size(); at += dc::usize{1} << 20) {
            const dc::u8 head[] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x04, 0x00, 0x00, 0xFF, 0xDA, 0x00, 0x02};
            std::copy(std::begin(head), std::end(head), b.begin() + static_cast<std::ptrdiff_t>(at));
            b[at + 65534] = 0xFF;
            b[at + 65535] = 0xD9;
        }
        return b;
    }();
    dc::fs::MemorySource source(bytes, 512);
    dc::usize count = 0;
    for (auto _ : state) {
        auto items = dc::fs::find_lost_files(source, {{0, bytes.size()}});
        if (!items.ok()) {
            state.SkipWithError("find_lost_files failed");
            break;
        }
        count = items.value().size();
        benchmark::DoNotOptimize(items);
    }
    state.counters["files"] = static_cast<double>(count);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}
BENCHMARK(BM_LostFileSearch)->Unit(benchmark::kMillisecond);

/// Searches a disc of two sessions (about 48 MiB) with the full scan, then lists the 500 files of session 1 that
/// session 2 does not have.
void BM_SessionScan(benchmark::State& state) {
    static const std::vector<dc::u8> disc = [] {
        dc::fs::IsoBuilder first;
        for (int i = 0; i < 500; ++i) {
            const std::string name = "/F" + std::to_string(i / 50) + "/FILE" + std::to_string(i) + ".BIN";
            (void)first.add_file(name, 4096, {},
                                 dc::fs::bytes_reader(std::vector<dc::u8>(4096, static_cast<dc::u8>(i))));
        }
        dc::fs::MemorySink sink1(2048);
        auto r1 = first.build(sink1, {});
        std::vector<dc::u8> d = sink1.take();
        dc::fs::IsoBuilder second;
        (void)second.add_file("/NEW.BIN", 4096, {}, dc::fs::bytes_reader(std::vector<dc::u8>(4096, 7)));
        dc::fs::IsoBuildOptions o;
        o.session_start = (r1.ok() ? r1.value().blocks : 0) + dc::fs::kSessionGap;
        dc::fs::MemorySink sink2(2048);
        (void)second.build(sink2, o);
        d.resize(static_cast<dc::usize>(o.session_start) * 2048, 0);
        const std::vector<dc::u8> s2 = sink2.take();
        d.insert(d.end(), s2.begin(), s2.end());
        d.resize(d.size() + dc::usize{12000} * 2048, 0);
        return d;
    }();
    dc::fs::MemorySource source(disc, 2048);
    dc::fs::SessionScanOptions options;
    options.full_scan = true;
    dc::usize count = 0;
    for (auto _ : state) {
        auto volumes = dc::fs::find_session_volumes(source, {}, options);
        if (!volumes.ok() || volumes.value().size() != 2) {
            state.SkipWithError("find_session_volumes failed");
            break;
        }
        auto files = dc::fs::earlier_session_files(source, volumes.value());
        if (!files.ok()) {
            state.SkipWithError("earlier_session_files failed");
            break;
        }
        count = files.value().size();
        benchmark::DoNotOptimize(files);
    }
    state.counters["files"] = static_cast<double>(count);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(disc.size()));
}
BENCHMARK(BM_SessionScan)->Unit(benchmark::kMillisecond);

/// Makes 4 MiB of LZNT1 chunks: in each chunk, 16 literal bytes, then back references of 16 bytes to them, with the
/// offset and length bits that each position of the chunk uses.
std::vector<dc::u8> lznt1_bench_data() {
    std::vector<dc::u8> out;
    for (int chunk = 0; chunk < 1024; ++chunk) {
        std::vector<dc::u8> body;
        dc::usize pos = 0;
        for (int group = 0; group < 2; ++group) {
            body.push_back(0);
            for (int i = 0; i < 8; ++i) {
                body.push_back(static_cast<dc::u8>(static_cast<dc::usize>(chunk) + pos));
                ++pos;
            }
        }
        while (pos < 4096) {
            const dc::usize flag_at = body.size();
            body.push_back(0);
            for (unsigned bit = 0; bit < 8 && pos < 4096; ++bit) {
                unsigned offset_bits = 4;
                for (dc::usize p = pos - 1; p >= 0x10; p >>= 1U) {
                    ++offset_bits;
                }
                const dc::usize length = std::min<dc::usize>(16, 4096 - pos);
                if (length < 3) {
                    body.push_back(0x20);
                    ++pos;
                    continue;
                }
                const auto token = static_cast<dc::u16>(((16U - 1U) << (16U - offset_bits)) | (length - 3));
                body.push_back(static_cast<dc::u8>(token & 0xFFU));
                body.push_back(static_cast<dc::u8>(token >> 8U));
                body[flag_at] = static_cast<dc::u8>(body[flag_at] | (1U << bit));
                pos += length;
            }
        }
        const auto header = static_cast<dc::u16>((body.size() - 1) | 0xB000U);
        out.push_back(static_cast<dc::u8>(header & 0xFFU));
        out.push_back(static_cast<dc::u8>(header >> 8U));
        out.insert(out.end(), body.begin(), body.end());
    }
    out.push_back(0);
    out.push_back(0);
    return out;
}

/// Expands 4 MiB of LZNT1 data, as a read of a compressed NTFS file does.
void BM_Lznt1Decompress(benchmark::State& state) {
    const auto packed = lznt1_bench_data();
    std::vector<dc::u8> out(dc::usize{4} << 20);
    for (auto _ : state) {
        auto n = dc::fs::lznt1_decompress(packed, out);
        if (!n.ok() || n.value() != out.size()) {
            state.SkipWithError("lznt1_decompress failed");
            break;
        }
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(out.size()));
}
BENCHMARK(BM_Lznt1Decompress)->Unit(benchmark::kMillisecond);

/// Gives an exFAT volume of 128 MiB in memory, made once: 20 folders of 50 files of 3000 bytes, and a file of 32 MiB
/// whose clusters are in a FAT chain (every second cluster).
const std::vector<dc::u8>& exfat_bench_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::test::ExfatImage img(262144);
        const std::vector<dc::u8> small(3000, 0x5A);
        std::vector<dc::u8> root;
        for (int f = 0; f < 20; ++f) {
            std::vector<dc::u8> folder;
            for (int i = 0; i < 50; ++i) {
                const dc::u32 at = img.allocate(1, false);
                img.write_data(at, small, false);
                std::u16string name = u"file number ";
                for (const char c : std::to_string(f * 50 + i) + ".txt") {
                    name.push_back(static_cast<char16_t>(c));
                }
                const auto set = dc::fs::test::ExfatImage::entry_set(name, 0x20, at, small.size(), small.size(), true);
                folder.insert(folder.end(), set.begin(), set.end());
            }
            const auto clusters = static_cast<dc::u32>((folder.size() + 4095) / 4096);
            const dc::u32 at = img.allocate(clusters, false);
            img.write_data(at, folder, false);
            std::u16string name = u"folder ";
            for (const char c : std::to_string(f)) {
                name.push_back(static_cast<char16_t>(c));
            }
            const auto set = dc::fs::test::ExfatImage::entry_set(name, 0x10, at, dc::u64{clusters} * 4096,
                                                                 dc::u64{clusters} * 4096, true);
            root.insert(root.end(), set.begin(), set.end());
        }
        const std::vector<dc::u8> big(dc::usize{32} << 20, 0xA5);
        const dc::u32 big_at = img.allocate(static_cast<dc::u32>(big.size() / 4096), true);
        img.write_data(big_at, big, true);
        const auto set = dc::fs::test::ExfatImage::entry_set(u"big.bin", 0x20, big_at, big.size(), big.size(), false);
        root.insert(root.end(), set.begin(), set.end());
        std::copy(root.begin(), root.end(), img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
        return img.bytes;
    }();
    return bytes;
}

/// Opens the exFAT volume of exfat_bench_volume() and walks its 1000 files and 20 folders: the entry sets and
/// their checksums.
void BM_ExfatOpenWalk(benchmark::State& state) {
    dc::fs::MemorySource source(exfat_bench_volume(), 512);
    for (auto _ : state) {
        auto volume = dc::fs::open_exfat(source);
        if (!volume.ok()) {
            state.SkipWithError("open_exfat failed");
            break;
        }
        dc::usize count = 0;
        auto walked = volume.value().walk([&](const std::string&, const dc::fs::Entry&) {
            ++count;
            return true;
        });
        benchmark::DoNotOptimize(walked);
        benchmark::DoNotOptimize(count);
    }
}
BENCHMARK(BM_ExfatOpenWalk)->Unit(benchmark::kMillisecond);

/// Reads the file of 32 MiB of exfat_bench_volume() in 64 KiB reads along its FAT chain.
void BM_ExfatRead(benchmark::State& state) {
    dc::fs::MemorySource source(exfat_bench_volume(), 512);
    auto volume = dc::fs::open_exfat(source);
    auto file = volume.ok() ? volume.value().find("/big.bin") : dc::Result<dc::fs::Entry>(volume.error());
    if (!file.ok()) {
        state.SkipWithError("open_exfat or find failed");
        return;
    }
    std::vector<dc::u8> buffer(64 * 1024);
    for (auto _ : state) {
        for (dc::u64 at = 0; at < file.value().size; at += buffer.size()) {
            auto n = volume.value().read(file.value(), at, buffer);
            benchmark::DoNotOptimize(n);
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(file.value().size));
}
BENCHMARK(BM_ExfatRead)->Unit(benchmark::kMillisecond);

/// Gives an exFAT volume of 64 MiB in memory, made once: 20 folders of 50 deleted files of 3000 bytes (the InUse
/// bits of their entry sets are clear). The volume has no allocation bitmap, so the scan uses the FAT.
const std::vector<dc::u8>& exfat_deleted_volume() {
    static const std::vector<dc::u8> bytes = [] {
        dc::fs::test::ExfatImage img(131072);
        std::vector<dc::u8> small(3000);
        std::vector<dc::u8> root;
        for (int f = 0; f < 20; ++f) {
            std::vector<dc::u8> folder;
            for (int i = 0; i < 50; ++i) {
                for (dc::usize k = 0; k < small.size(); ++k) {
                    small[k] = static_cast<dc::u8>((k + static_cast<dc::usize>(i)) * 2654435761U >> 24U);
                }
                const dc::u32 at = img.allocate(1, false);
                img.write_data(at, small, false);
                std::u16string name = u"file number ";
                for (const char c : std::to_string(f * 50 + i) + ".txt") {
                    name.push_back(static_cast<char16_t>(c));
                }
                auto set = dc::fs::test::ExfatImage::entry_set(name, 0x20, at, small.size(), small.size(), true);
                for (dc::usize e = 0; e < set.size(); e += 32) {
                    set[e] &= 0x7F;
                }
                folder.insert(folder.end(), set.begin(), set.end());
            }
            const auto clusters = static_cast<dc::u32>((folder.size() + 4095) / 4096);
            const dc::u32 at = img.allocate(clusters, true);
            img.write_data(at, folder, true);
            std::u16string name = u"folder ";
            for (const char c : std::to_string(f)) {
                name.push_back(static_cast<char16_t>(c));
            }
            const auto set = dc::fs::test::ExfatImage::entry_set(name, 0x10, at, dc::u64{clusters} * 4096,
                                                                 dc::u64{clusters} * 4096, false);
            root.insert(root.end(), set.begin(), set.end());
        }
        std::copy(root.begin(), root.end(), img.bytes.begin() + static_cast<std::ptrdiff_t>(img.cluster_at(4)));
        return img.bytes;
    }();
    return bytes;
}

/// Finds the 1000 deleted files of exfat_deleted_volume() with ExfatVolume::deleted(): the entry sets, their
/// checksums with the InUse bits set again, the free clusters and the check of the data.
void BM_ExfatDeletedScan(benchmark::State& state) {
    dc::fs::MemorySource source(exfat_deleted_volume(), 512);
    auto volume = dc::fs::open_exfat(source);
    if (!volume.ok()) {
        state.SkipWithError("open_exfat failed");
        return;
    }
    dc::usize count = 0;
    for (auto _ : state) {
        auto items = volume.value().deleted();
        if (!items.ok()) {
            state.SkipWithError("deleted failed");
            break;
        }
        count = items.value().size();
        benchmark::DoNotOptimize(items);
    }
    state.counters["files"] = static_cast<double>(count);
}
BENCHMARK(BM_ExfatDeletedScan)->Unit(benchmark::kMillisecond);

/// Builds a UDF 2.50 volume with 1600 small files in 40 folders and one file of 8 MiB.
std::vector<dc::u8> udf_volume() {
    dc::fs::IsoBuilder b;
    const dc::fs::DateTime d{2026, 12, 13, 12, 0, 0, 0};
    for (int i = 0; i < 1600; ++i) {
        (void)b.add_file("/folder " + std::to_string(i % 40) + "/file " + std::to_string(i) + ".txt", 100, d,
                         dc::fs::bytes_reader(std::vector<dc::u8>(100, 1)));
    }
    (void)b.add_file("/sources/install.wim", 8U << 20U, d, dc::fs::bytes_reader(std::vector<dc::u8>(8U << 20U, 2)));
    dc::fs::IsoBuildOptions o;
    o.header = dc::fs::default_header("bench", "UDF", d);
    o.udf = dc::fs::UdfRevision::r2_50;
    o.iso9660 = false;
    dc::fs::MemorySink sink(2048);
    (void)b.build(sink, o);
    return sink.take();
}

/// Opens a UDF 2.50 volume and walks its 1600 files in 40 folders: the file identifiers, the file entries and the
/// metadata partition.
void BM_UdfWalk(benchmark::State& state) {
    dc::fs::MemorySource source(udf_volume(), 2048);
    for (auto _ : state) {
        auto volume = dc::fs::open_udf(source);
        dc::usize n = 0;
        (void)volume.value().walk([&n](const std::string&, const dc::fs::Entry&) {
            ++n;
            return true;
        });
        benchmark::DoNotOptimize(n);
    }
}
BENCHMARK(BM_UdfWalk)->Unit(benchmark::kMillisecond);

/// Reads the 8 MiB file of a UDF volume in 1 MiB parts, as a copy to a USB drive does.
void BM_UdfRead(benchmark::State& state) {
    dc::fs::MemorySource source(udf_volume(), 2048);
    auto volume = dc::fs::open_udf(source).value();
    const auto wim = volume.find("/sources/install.wim").value();
    std::vector<dc::u8> buffer(1U << 20U);
    for (auto _ : state) {
        for (dc::u64 at = 0; at < wim.size; at += buffer.size()) {
            benchmark::DoNotOptimize(volume.read(wim, at, buffer).value());
        }
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wim.size));
}
BENCHMARK(BM_UdfRead);

}  // namespace

/// Splits a WIM image of 64 MiB (2048 resources of 32 KiB and one metadata resource) into parts of 16 MiB, and reads
/// all the parts in pieces of 1 MiB, as a FAT32 write reads them.
void BM_WimSplit(benchmark::State& state) {
    using dc::u64;
    using dc::u8;
    constexpr u64 kResource = 32768;
    constexpr u64 kCount = 2048;
    std::vector<u8> wim(0xD0 + 4096 + kCount * kResource, 0x33);
    std::fill(wim.begin(), wim.begin() + 0xD0, u8{0});
    std::memcpy(wim.data(), "MSWIM\0\0\0", 8);
    const auto put = [&wim](u64 at, u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            wim[static_cast<std::size_t>(at) + static_cast<std::size_t>(i)] = static_cast<u8>(v >> (8 * i));
        }
    };
    put(0x08, 0xD0, 4);
    put(0x0C, 0x10D00, 4);
    put(0x28, 1, 2);
    put(0x2A, 1, 2);
    put(0x2C, 1, 4);
    std::vector<u8> table((kCount + 1) * 50, 0);
    const auto entry = [&table](u64 i, u64 size, u8 flags, u64 offset) {
        u8* e = &table[static_cast<std::size_t>(i * 50)];
        for (int b = 0; b < 7; ++b) {
            e[b] = static_cast<u8>(size >> (8 * b));
        }
        e[7] = flags;
        for (int b = 0; b < 8; ++b) {
            e[8 + b] = static_cast<u8>(offset >> (8 * b));
            e[16 + b] = static_cast<u8>(size >> (8 * b));
        }
        e[24] = 1;
        e[26] = 1;
    };
    entry(0, 4096, 2, 0xD0);
    for (u64 i = 0; i < kCount; ++i) {
        entry(i + 1, kResource, 0, 0xD0 + 4096 + i * kResource);
    }
    const u64 table_at = wim.size();
    wim.insert(wim.end(), table.begin(), table.end());
    put(0x30, table.size(), 7);
    put(0x38, table_at, 8);
    put(0x40, table.size(), 8);
    put(0x50, wim.size(), 8);
    const dc::fs::FatReader read = [&wim](u64 offset, std::span<u8> out) -> dc::Result<void> {
        std::memcpy(out.data(), wim.data() + offset, out.size());
        return {};
    };
    dc::fs::WimSplitOptions options;
    options.max_part_bytes = u64{16} << 20;
    std::vector<u8> buffer(std::size_t{1} << 20);
    for (auto _ : state) {
        auto parts = dc::fs::split_wim(wim.size(), read, "install", options);
        if (!parts.ok()) {
            state.SkipWithError(parts.error().message.c_str());
            break;
        }
        for (const auto& part : parts.value()) {
            for (u64 at = 0; at < part.size; at += buffer.size()) {
                const auto n = static_cast<std::size_t>(std::min<u64>(buffer.size(), part.size - at));
                auto ok = part.read(at, std::span<u8>(buffer).first(n));
                benchmark::DoNotOptimize(ok.ok());
            }
        }
        benchmark::DoNotOptimize(buffer.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wim.size()));
}
BENCHMARK(BM_WimSplit)->Unit(benchmark::kMillisecond);

/// Writes an ISO file of 16 MiB (8192 sectors) as a CloneCD image: each sector is encoded as a raw Mode 1 sector,
/// and the Q sub-channel is made for each sector.
void BM_CloneCdWrite(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_clonecd";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok()) {
        state.SkipWithError("Cannot open the ISO file");
        return;
    }
    for (auto _ : state) {
        auto written = dc::fs::write_clonecd(folder / "out.ccd", *image.value());
        benchmark::DoNotOptimize(written);
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2352);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_CloneCdWrite)->Unit(benchmark::kMillisecond);

/// Writes an ISO file of 16 MiB (8192 sectors) as an Alcohol image: each sector is encoded as a raw Mode 1 sector
/// in the MDF file.
void BM_AlcoholWrite(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_alcohol";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok()) {
        state.SkipWithError("Cannot open the ISO file");
        return;
    }
    for (auto _ : state) {
        auto written = dc::fs::write_alcohol(folder / "out.mds", *image.value());
        benchmark::DoNotOptimize(written);
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2352);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_AlcoholWrite)->Unit(benchmark::kMillisecond);

/// Writes an ISO file of 16 MiB (8192 sectors) as a Nero image: each sector is encoded as a raw Mode 1 sector.
void BM_NeroWrite(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_nero";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok()) {
        state.SkipWithError("Cannot open the ISO file");
        return;
    }
    for (auto _ : state) {
        auto written = dc::fs::write_nero(folder / "out.nrg", *image.value());
        benchmark::DoNotOptimize(written);
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2352);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_NeroWrite)->Unit(benchmark::kMillisecond);

/// Writes an ISO file of 16 MiB (8192 sectors) as an IsoBuster image (an IBP file and 2048-byte sectors in the IBQ
/// file), then opens the image and reads all sectors back through the sector map.
void BM_IbpWriteRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_ibp";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok()) {
        state.SkipWithError("Cannot open the ISO file");
        return;
    }
    std::vector<u8> raw(std::size_t{64} * 2352);
    for (auto _ : state) {
        auto written = dc::fs::write_ibp(folder / "out.ibp", *image.value());
        if (!written.ok()) {
            state.SkipWithError("Cannot write the IBP image");
            break;
        }
        auto copy = dc::fs::open_ibp(folder / "out.ibp");
        if (!copy.ok()) {
            state.SkipWithError("Cannot open the IBP image");
            break;
        }
        for (dc::s32 lba = 0; lba < 8192; lba += 64) {
            auto r = copy.value()->read_raw(lba, 64, raw);
            benchmark::DoNotOptimize(r);
        }
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2048);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_IbpWriteRead)->Unit(benchmark::kMillisecond);

/// Reads 16 MiB of 2048-byte sectors from an IBQ file in which every second sector is missing: the reader joins the
/// runs of the sector map and fills the missing sectors with zeros.
void BM_IbqSparseRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_ibq";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048, 0x5A);
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok() || !dc::fs::write_ibp(folder / "out.ibp", *image.value()).ok()) {
        state.SkipWithError("Cannot write the IBP image");
        return;
    }
    // Mark every second sector missing in the bitmap (index kind 3), and fix the checksum.
    {
        std::fstream f(folder / "out.ibp", std::ios::in | std::ios::out | std::ios::binary);
        std::vector<u8> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        /// Reads a little-endian field of the plain header block.
        const auto get = [&b](std::size_t at, std::size_t n) {
            std::uint64_t v = 0;
            for (std::size_t i = 0; i < n; ++i) {
                v |= std::uint64_t{static_cast<u8>(b[at + i] ^ 0x14)} << (8 * i);
            }
            return v;
        };
        const auto bitmap = static_cast<std::size_t>(get(0x60, 8));
        const auto index = static_cast<std::size_t>(get(0xF0, 8));
        std::fill_n(b.begin() + static_cast<std::ptrdiff_t>(bitmap), 1024, u8{0xAA});
        b[index] = 3;
        f.seekp(0);
        f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
    auto copy = dc::fs::open_ibp(folder / "out.ibp");
    if (!copy.ok()) {
        state.SkipWithError("Cannot open the IBP image");
        return;
    }
    auto source = copy.value()->track_source(0);
    std::vector<u8> user(std::size_t{256} * 2048);
    for (auto _ : state) {
        for (std::uint64_t first = 0; first < 8192; first += 256) {
            auto r = source.value()->read(first, 256, user);
            benchmark::DoNotOptimize(r);
        }
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2048);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_IbqSparseRead)->Unit(benchmark::kMillisecond);

/// Writes an ISO file of 16 MiB (8192 sectors) as a DiscJuggler image (each sector encoded as a raw Mode 1 sector),
/// then opens the image and reads all sectors back.
void BM_DiscJugglerWriteRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_cdi";
    std::filesystem::create_directories(folder);
    {
        std::vector<u8> iso(std::size_t{8192} * 2048);
        for (std::size_t i = 0; i < iso.size(); ++i) {
            iso[i] = static_cast<u8>(i * 31 + (i >> 11));
        }
        std::ofstream out(folder / "in.iso", std::ios::binary);
        out.write(reinterpret_cast<const char*>(iso.data()), static_cast<std::streamsize>(iso.size()));
    }
    auto image = dc::fs::open_iso_image(folder / "in.iso");
    if (!image.ok()) {
        state.SkipWithError("Cannot open the ISO file");
        return;
    }
    std::vector<u8> raw(std::size_t{8192} * 2352);
    for (auto _ : state) {
        auto written = dc::fs::write_discjuggler(folder / "out.cdi", *image.value());
        auto opened = dc::fs::open_discjuggler(folder / "out.cdi");
        if (!written.ok() || !opened.ok() || !opened.value()->read_raw(0, 8192, raw).ok()) {
            state.SkipWithError("The DiscJuggler write or read failed");
            break;
        }
        benchmark::DoNotOptimize(raw.data());
    }
    state.SetBytesProcessed(state.iterations() * std::int64_t{8192} * 2352 * 2);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_DiscJugglerWriteRead)->Unit(benchmark::kMillisecond);

/// Writes a 16 MiB source as a DMG file with the chunk compression of the argument (0 raw, 1 zlib, 2 bzip2,
/// 3 LZFSE, 4 LZMA), then reads all of it back.
void BM_DmgWriteRead(benchmark::State& state) {
    dc::fs::DmgOptions options;
    options.compression = static_cast<dc::fs::DmgCompression>(state.range(0));
    if (!dc::fs::dmg_compression_available(options.compression)) {
        state.SkipWithError("This build does not have the compression");
        return;
    }
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_dmg";
    std::filesystem::create_directories(folder);
    std::vector<u8> bytes(std::size_t{16} << 20);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>((i * 2654435761U) >> 29U);
    }
    dc::fs::MemorySource source(bytes, 2048);
    std::vector<u8> back(bytes.size());
    for (auto _ : state) {
        auto written = dc::fs::write_dmg(folder / "out.dmg", source, options);
        auto opened = dc::fs::open_dmg_source(folder / "out.dmg");
        if (!written.ok() || !opened.ok() ||
            !opened.value()->read(0, static_cast<dc::u32>(bytes.size() / 512), back).ok()) {
            state.SkipWithError("The DMG write or read failed");
            break;
        }
        benchmark::DoNotOptimize(back.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_DmgWriteRead)->DenseRange(0, 4)->Unit(benchmark::kMillisecond);

/// Writes a 16 MiB source as an encrypted raw DMG file (AES-128 or AES-256 from the argument), then reads all of it
/// back with the password: the AES-CBC and HMAC-SHA1 work of each 512-byte block.
void BM_DmgEncryptedWriteRead(benchmark::State& state) {
    if (!dc::fs::dmg_encryption_available()) {
        state.SkipWithError("This build has no OpenSSL");
        return;
    }
    dc::fs::DmgOptions options;
    options.compression = dc::fs::DmgCompression::raw;
    options.password = "benchmark";
    options.key_bits = static_cast<dc::u32>(state.range(0));
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_dmg_aes";
    std::filesystem::create_directories(folder);
    std::vector<u8> bytes(std::size_t{16} << 20);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>((i * 2654435761U) >> 29U);
    }
    dc::fs::MemorySource source(bytes, 2048);
    std::vector<u8> back(bytes.size());
    for (auto _ : state) {
        auto written = dc::fs::write_dmg(folder / "out.dmg", source, options);
        auto opened = dc::fs::open_dmg_source(folder / "out.dmg", {"benchmark"});
        if (!written.ok() || !opened.ok() ||
            !opened.value()->read(0, static_cast<dc::u32>(bytes.size() / 512), back).ok()) {
            state.SkipWithError("The encrypted DMG write or read failed");
            break;
        }
        benchmark::DoNotOptimize(back.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_DmgEncryptedWriteRead)->Arg(128)->Arg(256)->Unit(benchmark::kMillisecond);

namespace {

/// Gives bytes like audio samples, without a sync pattern: the worst case of a search for the first sector.
std::vector<u8> audio_like(usize size) {
    std::vector<u8> bytes(size);
    for (usize i = 0; i < size; ++i) {
        bytes[i] = static_cast<u8>((i * 2654435761U) >> 24U);
    }
    return bytes;
}

/// Gives count raw Mode 1 sectors from LBA 0, with stride bytes from one to the next.
std::vector<u8> raw_data_sectors(dc::u32 count, dc::u32 stride) {
    std::vector<u8> bytes(usize{count} * stride);
    std::array<u8, dc::fs::kUserSectorBytes> user{};
    for (dc::u32 i = 0; i < count; ++i) {
        dc::fs::encode_mode1_sector(
            i, user, std::span<u8, dc::fs::kRawSectorBytes>(bytes.data() + usize{i} * stride, dc::fs::kRawSectorBytes));
    }
    return bytes;
}

/// Searches 8 MiB of audio for a raw sector. A container of an audio CD makes the scan search all of its window.
void BM_FindCdSync(benchmark::State& state) {
    const auto bytes = audio_like(usize{8} << 20U);
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::fs::find_cd_sync(bytes));
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
}
BENCHMARK(BM_FindCdSync)->Unit(benchmark::kMillisecond);

/// Examines the headers of 4096 raw sectors, as the scan of a raw image or a container does for each sector.
void BM_ClassifyRawSectors(benchmark::State& state) {
    const auto stride = static_cast<dc::u32>(state.range(0));
    const auto bytes = raw_data_sectors(4096, stride);
    std::vector<dc::s32> lbas(4096);
    std::vector<u8> modes(4096);
    for (auto _ : state) {
        dc::fs::classify_raw_sectors(bytes, stride, lbas, modes);
        benchmark::DoNotOptimize(lbas.data());
    }
    state.SetItemsProcessed(state.iterations() * 4096);
}
BENCHMARK(BM_ClassifyRawSectors)->Arg(2352)->Arg(2448);

/// Opens a container of 20000 raw sectors after a descriptor of 4 KiB: the full scan of the data at open.
void BM_OpenScannedImage(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_bench_scanned";
    std::filesystem::create_directories(folder);
    auto bytes = audio_like(4096);
    const auto sectors = raw_data_sectors(20000, dc::fs::kRawSectorBytes);
    bytes.insert(bytes.end(), sectors.begin(), sectors.end());
    {
        std::ofstream out(folder / "disc.pdi", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    for (auto _ : state) {
        auto image = dc::fs::open_scanned_image(folder / "disc.pdi");
        if (!image.ok()) {
            state.SkipWithError("The scan failed");
            break;
        }
        benchmark::DoNotOptimize(image.value().get());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(bytes.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_OpenScannedImage)->Unit(benchmark::kMillisecond);

/// Applies the scrambler to one sector: the work for each data sector of a scrambled dump.
void BM_ScrambleCdSector(benchmark::State& state) {
    std::array<u8, dc::fs::kRawSectorBytes> raw{};
    for (auto _ : state) {
        dc::fs::scramble_cd_sector(raw);
        benchmark::DoNotOptimize(raw.data());
        benchmark::ClobberMemory();
    }
    state.SetBytesProcessed(state.iterations() * dc::fs::kRawSectorBytes);
}
BENCHMARK(BM_ScrambleCdSector);

/// Makes a scrambled dump of 20000 Mode 1 sectors in a folder: a .scm file without companions.
std::filesystem::path make_scrambled_dump(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    auto bytes = raw_data_sectors(20000, dc::fs::kRawSectorBytes);
    for (usize at = 0; at < bytes.size(); at += dc::fs::kRawSectorBytes) {
        dc::fs::scramble_cd_sector(std::span<u8, dc::fs::kRawSectorBytes>(&bytes[at], dc::fs::kRawSectorBytes));
    }
    std::ofstream out(folder / "disc.scm", std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return folder / "disc.scm";
}

/// Opens a scrambled dump without a TOC (the full scan of the headers), and reads all its sectors.
void BM_ScrambledImage(benchmark::State& state) {
    const auto folder = std::filesystem::temp_directory_path() / "dc_bench_scrambled";
    const auto file = make_scrambled_dump(folder);
    std::vector<u8> out(usize{64} * dc::fs::kRawSectorBytes);
    dc::s64 bytes = 0;
    for (auto _ : state) {
        auto image = dc::fs::open_scrambled_image(file);
        if (!image.ok()) {
            state.SkipWithError("The open failed");
            break;
        }
        if (state.range(0) != 0) {
            for (dc::s32 lba = 0; lba + 64 <= image.value()->layout().end(); lba += 64) {
                if (!image.value()->read_raw(lba, 64, out).ok()) {
                    state.SkipWithError("The read failed");
                    break;
                }
            }
        }
        benchmark::DoNotOptimize(out.data());
        bytes += dc::s64{20000} * dc::fs::kRawSectorBytes;
    }
    state.SetBytesProcessed(bytes);
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ScrambledImage)->ArgName("read")->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Opens the BlindWrite vector with two sessions: the search of the descriptor for its data blocks and sessions.
void BM_OpenBlindWrite(benchmark::State& state) {
    const auto file = std::filesystem::path(DC_DISC_CONTAINER_VECTORS) / "bw6.b6t";
    for (auto _ : state) {
        auto image = dc::fs::open_blindwrite(file);
        if (!image.ok()) {
            state.SkipWithError("The BlindWrite open failed");
            break;
        }
        benchmark::DoNotOptimize(image.value().get());
    }
}
BENCHMARK(BM_OpenBlindWrite);

/// Gives 16 MiB of disk data: a third random, a third zeros and a third text-like, as a used drive has.
std::vector<u8> ewf_media() {
    std::vector<u8> data(std::size_t{16} << 20U);
    dc::u32 x = 2026;
    for (usize i = 0; i < data.size(); ++i) {
        const usize part = (i / 65536) % 3;
        x = x * 1103515245U + 12345U;
        data[i] = part == 0 ? static_cast<u8>(x >> 24U) : (part == 1 ? u8{0} : static_cast<u8>("DeckCast "[i % 9]));
    }
    return data;
}

/// Writes an E01 image of a 16 MiB source and opens it.
dc::Result<std::unique_ptr<dc::fs::EwfImage>> ewf_image(const std::filesystem::path& folder,
                                                        const std::vector<u8>& data) {
    dc::fs::MemorySource source(data, 512);
    auto written = dc::fs::write_ewf(folder / "bench.E01", source);
    if (!written.ok()) {
        return written.error();
    }
    return dc::fs::EwfImage::open(written.value().files[0]);
}

}  // namespace

/// Writes 16 MiB as an E01 (argument 1) or Ex01 (argument 2) image with fast zlib compression: the hot path of an
/// acquisition (read, MD5 and SHA-1, compress, write).
void BM_EwfWrite(benchmark::State& state) {
    const auto data = ewf_media();
    dc::fs::MemorySource source(data, 512);
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_ewf_write";
    std::filesystem::create_directories(folder);
    dc::fs::EwfWriteOptions options;
    options.version = static_cast<int>(state.range(0));
    for (auto _ : state) {
        auto report = dc::fs::write_ewf(folder / "bench.E01", source, options);
        if (!report.ok()) {
            state.SkipWithError("write_ewf failed");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(data.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_EwfWrite)->Arg(1)->Arg(2)->Unit(benchmark::kMillisecond);

/// Reads all sectors of a 16 MiB E01 image in runs of 64 KiB: the chunk expansion and the chunk cache.
void BM_EwfRead(benchmark::State& state) {
    const auto data = ewf_media();
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_ewf_read";
    std::filesystem::create_directories(folder);
    auto image = ewf_image(folder, data);
    if (!image.ok()) {
        state.SkipWithError("The EWF image could not be made");
        return;
    }
    std::vector<u8> buffer(65536);
    for (auto _ : state) {
        for (u64 at = 0; at < data.size(); at += buffer.size()) {
            auto r = image.value()->read(at / 512, 128, buffer);
            benchmark::DoNotOptimize(r.ok());
        }
        benchmark::DoNotOptimize(buffer.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(data.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_EwfRead)->Unit(benchmark::kMillisecond);

/// Checks a 16 MiB E01 image: each chunk, and the MD5 and SHA-1 of all media data (verify_ewf()).
void BM_EwfVerify(benchmark::State& state) {
    const auto data = ewf_media();
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_ewf_verify";
    std::filesystem::create_directories(folder);
    auto image = ewf_image(folder, data);
    if (!image.ok()) {
        state.SkipWithError("The EWF image could not be made");
        return;
    }
    for (auto _ : state) {
        auto report = dc::fs::verify_ewf(*image.value());
        if (!report.ok() || !report.value().ok()) {
            state.SkipWithError("verify_ewf failed");
            break;
        }
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(data.size()));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_EwfVerify)->Unit(benchmark::kMillisecond);

/// Writes a TAR file of one 32 MiB file (ustar headers, no compression) and reads the file back in 64 KiB parts
/// through the archive reader: the cost of the reader around libarchive.
void BM_ArchiveTarRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_tar";
    std::filesystem::create_directories(folder);
    const std::size_t size = std::size_t{32} << 20;
    std::vector<u8> tar(512, 0);
    std::memcpy(tar.data(), "big.bin", 7);
    std::snprintf(reinterpret_cast<char*>(&tar[100]), 8, "%07o", 0644);
    std::snprintf(reinterpret_cast<char*>(&tar[108]), 8, "%07o", 0);
    std::snprintf(reinterpret_cast<char*>(&tar[116]), 8, "%07o", 0);
    std::snprintf(reinterpret_cast<char*>(&tar[124]), 12, "%011zo", size);
    std::snprintf(reinterpret_cast<char*>(&tar[136]), 12, "%011o", 0);
    tar[156] = '0';
    std::memcpy(&tar[257],
                "ustar\0"
                "00",
                8);
    std::memset(&tar[148], ' ', 8);
    unsigned sum = 0;
    for (std::size_t i = 0; i < 512; ++i) {
        sum += tar[i];
    }
    std::snprintf(reinterpret_cast<char*>(&tar[148]), 8, "%06o", sum);
    tar[155] = ' ';
    tar.resize(512 + size + 1024, 0);
    for (std::size_t i = 0; i < size; ++i) {
        tar[512 + i] = static_cast<u8>((i * 2654435761U) >> 29U);
    }
    {
        std::ofstream out(folder / "bench.tar", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(tar.data()), static_cast<std::streamsize>(tar.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.tar");
        if (!archive.ok()) {
            state.SkipWithError("This build reads no TAR files (no libarchive)");
            break;
        }
        for (std::size_t at = 0; at < size; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The TAR read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(size));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ArchiveTarRead)->Unit(benchmark::kMillisecond);

/// Writes a version 4 compound file (4 KiB sectors) with one 32 MiB stream and reads the stream back in 64 KiB parts:
/// the chain of the FAT and the reads of runs of sectors, as for a cabinet in an MSI package.
void BM_CfbRead(benchmark::State& state) {
    using dc::u32;
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_cfb";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSector = 4096;
    constexpr std::size_t kSize = std::size_t{32} << 20;
    constexpr u32 kFatSectors = 9;
    constexpr u32 kDirSector = kFatSectors;
    constexpr u32 kFirstData = kDirSector + 1;
    constexpr u32 kDataSectors = static_cast<u32>(kSize / kSector);
    std::vector<u8> file((1 + kFirstData + kDataSectors) * kSector, 0);
    /// Writes a little-endian value.
    const auto put = [&file](std::size_t at, std::uint64_t v, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            file[at + i] = static_cast<u8>(v >> (8 * i));
        }
    };
    const std::array<u8, 8> sig{0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    std::copy(sig.begin(), sig.end(), file.begin());
    put(24, 0x3E, 2);
    put(26, 4, 2);
    put(28, 0xFFFE, 2);
    put(30, 12, 2);
    put(32, 6, 2);
    put(44, kFatSectors, 4);
    put(48, kDirSector, 4);
    put(56, 4096, 4);
    put(60, 0xFFFFFFFE, 4);
    put(68, 0xFFFFFFFE, 4);
    for (u32 i = 0; i < 109; ++i) {
        put(76 + 4 * i, i < kFatSectors ? i : 0xFFFFFFFF, 4);
    }
    for (u32 i = 0; i < kFatSectors * 1024; ++i) {
        u32 next = 0xFFFFFFFF;
        if (i < kFatSectors) {
            next = 0xFFFFFFFD;
        } else if (i == kDirSector || i == kFirstData + kDataSectors - 1) {
            next = 0xFFFFFFFE;
        } else if (i >= kFirstData && i < kFirstData + kDataSectors) {
            next = i + 1;
        }
        put(kSector + 4 * std::size_t{i}, next, 4);
    }
    const std::size_t dir = (std::size_t{kDirSector} + 1) * kSector;
    const std::u16string root = u"Root Entry";
    const std::u16string name = u"big.bin";
    for (std::size_t i = 0; i < root.size(); ++i) {
        put(dir + 2 * i, root[i], 2);
    }
    put(dir + 64, 2 * (root.size() + 1), 2);
    file[dir + 66] = 5;
    put(dir + 68, 0xFFFFFFFF, 4);
    put(dir + 72, 0xFFFFFFFF, 4);
    put(dir + 76, 1, 4);
    put(dir + 116, 0xFFFFFFFE, 4);
    for (std::size_t i = 0; i < name.size(); ++i) {
        put(dir + 128 + 2 * i, name[i], 2);
    }
    put(dir + 128 + 64, 2 * (name.size() + 1), 2);
    file[dir + 128 + 66] = 2;
    put(dir + 128 + 68, 0xFFFFFFFF, 4);
    put(dir + 128 + 72, 0xFFFFFFFF, 4);
    put(dir + 128 + 76, 0xFFFFFFFF, 4);
    put(dir + 128 + 116, kFirstData, 4);
    put(dir + 128 + 120, kSize, 8);
    for (std::size_t i = 0; i < kSize; ++i) {
        file[(std::size_t{kFirstData} + 1) * kSector + i] = static_cast<u8>((i * 2654435761U) >> 29U);
    }
    {
        std::ofstream out(folder / "bench.msi", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.msi");
        if (!archive.ok()) {
            state.SkipWithError(archive.error().message.c_str());
            break;
        }
        for (std::size_t at = 0; at < kSize; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kSize));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_CfbRead)->Unit(benchmark::kMillisecond);

/// Writes a StuffIt archive with an 8 MiB data fork of method 13 (text-like bytes with repeats) and reads the fork in
/// 64 KiB parts: the prefix codes, the matches and the CRC-16 check of the method 13 decoder.
void BM_StuffItMethod13(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_stuffit";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSize = std::size_t{8} << 20;
    std::vector<u8> data(kSize);
    std::uint32_t x = 1;
    for (std::size_t i = 0; i < kSize; ++i) {
        x = x * 1103515245U + 12345U;
        // Lines of a small alphabet with a copy of an earlier part now and then, as in text and code.
        data[i] = (x >> 28U) == 0 && i > 300 ? data[i - 200 - (x >> 20U) % 64] : static_cast<u8>('a' + (x >> 24U) % 20);
    }
    std::vector<dc::fs::test::SitItem> items(1);
    items[0].name = "bench";
    items[0].data.method = 13;
    items[0].data.plain = data;
    items[0].data.packed = dc::fs::test::sit_method13(data);
    {
        const auto sit = dc::fs::test::make_classic_sit(items);
        std::ofstream out(folder / "bench.sit", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(sit.data()), static_cast<std::streamsize>(sit.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.sit");
        if (!archive.ok()) {
            state.SkipWithError(archive.error().message.c_str());
            break;
        }
        for (std::size_t at = 0; at < kSize; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kSize));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_StuffItMethod13)->Unit(benchmark::kMillisecond);

/// Writes a SquashFS image with one 16 MiB file in LZ4 blocks of 128 KiB (text-like bytes) and reads the file in 64 KiB
/// parts: the block list, the block reads and the LZ4 decoder.
void BM_SquashFsRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_squashfs";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSize = std::size_t{16} << 20;
    std::vector<dc::fs::test::SquashItem> items(1);
    items[0].path = "data.bin";
    items[0].data.resize(kSize);
    std::uint32_t x = 7;
    for (std::size_t i = 0; i < kSize; ++i) {
        x = x * 1103515245U + 12345U;
        items[0].data[i] = (x >> 28U) == 0 && i > 300 ? items[0].data[i - 200 - (x >> 20U) % 64]
                                                      : static_cast<u8>('a' + (x >> 24U) % 20);
    }
    {
        const auto image = dc::fs::test::make_squashfs(items, 131072);
        std::ofstream out(folder / "bench.sqfs", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.sqfs");
        if (!archive.ok()) {
            state.SkipWithError(archive.error().message.c_str());
            break;
        }
        for (std::size_t at = 0; at < kSize; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kSize));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_SquashFsRead)->Unit(benchmark::kMillisecond);

/// Writes a CHM file with one 8 MiB file in the LZX section (text-like bytes, a 64 KiB window and reset intervals of
/// 64 KiB) and reads the file in 64 KiB parts: the LZX decoder (trees, matches, aligned offsets) and the frame cache.
void BM_ChmRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_chm";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSize = std::size_t{8} << 20;
    std::vector<dc::fs::test::ChmItem> items(1);
    items[0].path = "data.html";
    items[0].data.resize(kSize);
    std::uint32_t x = 11;
    for (std::size_t i = 0; i < kSize; ++i) {
        x = x * 1103515245U + 12345U;
        items[0].data[i] = (x >> 28U) < 3 && i > 300 ? items[0].data[i - 200 - (x >> 20U) % 64]
                                                     : static_cast<u8>('a' + (x >> 24U) % 20);
    }
    {
        const auto file = dc::fs::test::make_chm(items);
        std::ofstream out(folder / "bench.chm", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.chm");
        if (!archive.ok()) {
            state.SkipWithError(archive.error().message.c_str());
            break;
        }
        for (std::size_t at = 0; at < kSize; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kSize));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ChmRead)->Unit(benchmark::kMillisecond);

/// Writes an ARJ archive with an 8 MiB file of method 1 and one of method 4 (text-like bytes), and reads each file in
/// 64 KiB parts: the LZH block decoder, the method 4 decoder and the CRC-32 check. The argument is the method.
void BM_ArjRead(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_arj";
    std::filesystem::create_directories(folder);
    constexpr std::size_t kSize = std::size_t{8} << 20;
    std::vector<dc::fs::test::ArjItem> items(1);
    items[0].name = "data.txt";
    items[0].method = static_cast<u8>(state.range(0));
    items[0].data.resize(kSize);
    std::uint32_t x = 13;
    for (std::size_t i = 0; i < kSize; ++i) {
        x = x * 1103515245U + 12345U;
        items[0].data[i] = (x >> 28U) < 3 && i > 300 ? items[0].data[i - 200 - (x >> 20U) % 64]
                                                     : static_cast<u8>('a' + (x >> 24U) % 20);
    }
    {
        const auto file = dc::fs::test::make_arj(items);
        std::ofstream out(folder / "bench.arj", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    std::vector<u8> part(64 * 1024);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.arj");
        if (!archive.ok()) {
            state.SkipWithError(archive.error().message.c_str());
            break;
        }
        for (std::size_t at = 0; at < kSize; at += part.size()) {
            if (!archive.value()->read(0, at, part).ok()) {
                state.SkipWithError("The read failed");
                break;
            }
        }
        benchmark::DoNotOptimize(part.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(kSize));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_ArjRead)->Arg(1)->Arg(4)->Unit(benchmark::kMillisecond);

/// Decodes a BinHex 4.0 file with a 4 MiB data fork (with runs) and reads the fork: the 6-bit decoder, the run
/// decoder and the CRC checks.
void BM_BinHexDecode(benchmark::State& state) {
    using dc::u8;
    const auto folder = std::filesystem::temp_directory_path() / "dc_fs_bench_binhex";
    std::filesystem::create_directories(folder);
    const std::size_t size = std::size_t{4} << 20;
    std::vector<u8> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        // Text-like bytes with no 0x90 (the run marker), and a run of 64 equal bytes in each 512.
        data[i] = static_cast<u8>(i % 512 < 64 ? 'x' : 'a' + (i * 7 % 23));
    }
    /// The CRC of BinHex (XMODEM).
    const auto crc = [](const std::vector<u8>& bytes) {
        unsigned c = 0;
        for (const u8 b : bytes) {
            c ^= static_cast<unsigned>(b) << 8;
            for (int k = 0; k < 8; ++k) {
                c = (c & 0x8000U) != 0 ? ((c << 1) ^ 0x1021U) & 0xFFFFU : (c << 1) & 0xFFFFU;
            }
        }
        return c;
    };
    std::vector<u8> stream{4, 'B', 'e', 'n', 'c', 0, 'T', 'E', 'X', 'T', 't', 't', 'x', 't', 0, 0};
    for (int k = 3; k >= 0; --k) {
        stream.push_back(static_cast<u8>(size >> (8 * k)));
    }
    stream.insert(stream.end(), {0, 0, 0, 0});
    const unsigned header_crc = crc(stream);
    stream.push_back(static_cast<u8>(header_crc >> 8));
    stream.push_back(static_cast<u8>(header_crc));
    stream.insert(stream.end(), data.begin(), data.end());
    const unsigned data_crc = crc(data);
    stream.insert(stream.end(), {static_cast<u8>(data_crc >> 8), static_cast<u8>(data_crc), 0, 0});
    const std::string alphabet = "!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr";
    std::string text = "(This file must be converted with BinHex 4.0)\n:";
    unsigned bits = 0;
    int count = 0;
    for (const u8 b : stream) {
        bits = ((bits << 8) | b) & 0xFFFFFFU;
        count += 8;
        while (count >= 6) {
            count -= 6;
            text += alphabet[(bits >> count) & 0x3F];
            if (text.size() % 65 == 0) {
                text += '\n';
            }
        }
    }
    if (count > 0) {
        text += alphabet[(bits << (6 - count)) & 0x3F];
    }
    text += ":\n";
    {
        std::ofstream out(folder / "bench.hqx", std::ios::binary | std::ios::trunc);
        out << text;
    }
    std::vector<u8> back(size);
    for (auto _ : state) {
        auto archive = dc::fs::open_archive(folder / "bench.hqx");
        if (!archive.ok() || !archive.value()->read(0, 0, back).ok()) {
            state.SkipWithError("The BinHex decode failed");
            break;
        }
        benchmark::DoNotOptimize(back.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(size));
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}
BENCHMARK(BM_BinHexDecode)->Unit(benchmark::kMillisecond);
/// Reads one sector at a time through RawDriveSource, as a file system reader does on a USB drive (range 0), and
/// from the drive directly (range 1). The drive is in memory, so the result is the cost of the cache itself; on a
/// real drive each read that the cache saves is a USB command of about 0.2 to 1 ms.
static void BM_RawDriveSourceSectorReads(benchmark::State& state) {
    constexpr dc::u64 bytes = 32ULL * 1024 * 1024;
    const bool direct = state.range(0) == 1;
    auto memory = std::make_unique<dc::fs::MemoryDrive>(bytes, 512, 0x5A);
    dc::fs::MemoryDrive& raw = *memory;
    dc::fs::RawDriveSource source(std::move(memory));
    std::vector<dc::u8> out(512);
    dc::u64 sector = 0;
    for (auto _ : state) {
        auto read = direct ? raw.read(sector * 512, out) : source.read(sector, 1, out);
        benchmark::DoNotOptimize(read);
        sector = (sector + 1) % (bytes / 512);
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 512);
}
BENCHMARK(BM_RawDriveSourceSectorReads)->Arg(0)->Arg(1);

/// Probes one sector of random bytes for a file system: the cost at each sector of the deep scan of the free space,
/// where almost no sector has a signature.
static void BM_ProbeVolumeRandomSector(benchmark::State& state) {
    std::vector<dc::u8> bytes(4096);
    dc::u32 x = 12345;
    for (auto& b : bytes) {
        x = x * 1103515245U + 12345U;
        b = static_cast<dc::u8>(x >> 24U);
    }
    for (auto _ : state) {
        benchmark::DoNotOptimize(dc::fs::probe_volume(bytes));
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 512);
}
BENCHMARK(BM_ProbeVolumeRandomSector);

/// Makes the report of a 64 MiB disk with no table, with the deep scan (each sector) or the quick scan.
static void BM_PartitionReportScan(benchmark::State& state) {
    const bool deep = state.range(0) == 1;
    std::vector<dc::u8> bytes(64ULL * 1024 * 1024, 0);
    dc::u32 x = 7;
    for (auto& b : bytes) {
        x = x * 1103515245U + 12345U;
        b = static_cast<dc::u8>(x >> 24U);
    }
    dc::fs::MemorySource source(std::move(bytes), 512);
    dc::fs::PartitionScanOptions options;
    options.deep = deep;
    for (auto _ : state) {
        auto report = dc::fs::analyze_partitions(source, options);
        benchmark::DoNotOptimize(report);
    }
    state.SetBytesProcessed(static_cast<s64>(state.iterations()) * 64 * 1024 * 1024);
}
BENCHMARK(BM_PartitionReportScan)->Arg(0)->Arg(1)->Unit(benchmark::kMillisecond);

/// Reads the partition table of a 64 MiB disk of each scheme (the argument is the PartitionScheme, 0 for a disk with
/// no table), with three partitions. A disk with no table or with an Atari table tries each reader.
static void BM_ReadPartitionTable(benchmark::State& state) {
    const auto scheme = static_cast<dc::fs::PartitionScheme>(state.range(0));
    constexpr dc::u64 kDisk = 64ULL * 1024 * 1024;
    dc::fs::MemoryDrive drive(kDisk);
    if (scheme != dc::fs::PartitionScheme::none) {
        auto layout = dc::fs::PartitionLayout::make(scheme, kDisk).value();
        for (const char* kind : {"fat32", "linux", "swap"}) {
            dc::fs::LayoutEntry e;
            e.mbr_type = dc::fs::find_partition_kind(kind)->mbr_type;
            e.sectors = 8ULL * 1024 * 1024 / 512;
            e.name = "DH0";
            e.name.back() = kind[0];
            (void)layout.add(e);
        }
        (void)dc::fs::write_partition_layout(drive, layout);
    }
    dc::fs::MemorySource source(drive.bytes(), 512);
    for (auto _ : state) {
        auto table = dc::fs::read_partitions(source);
        benchmark::DoNotOptimize(table);
    }
    state.SetLabel(to_string(scheme));
}
BENCHMARK(BM_ReadPartitionTable)->DenseRange(0, 9);

/// Makes a layout of 60 partitions of 1 MiB on an Amiga disk, then renders it: the cost of the checks of each add.
static void BM_PartitionLayoutAdd(benchmark::State& state) {
    for (auto _ : state) {
        auto layout = dc::fs::PartitionLayout::make(dc::fs::PartitionScheme::amiga, 256ULL * 1024 * 1024).value();
        for (int i = 0; i < 60; ++i) {
            dc::fs::LayoutEntry e;
            e.mbr_type = 0x83;
            e.sectors = 2048;
            e.name = "DH" + std::to_string(i);
            (void)layout.add(e);
        }
        auto writes = dc::fs::render_partition_layout(layout);
        benchmark::DoNotOptimize(writes);
    }
}
BENCHMARK(BM_PartitionLayoutAdd)->Unit(benchmark::kMicrosecond);

/// Finds the name of boot code that the table does not know: the worst case, which makes each digest of the table.
static void BM_IdentifyBootCode(benchmark::State& state) {
    std::array<u8, dc::fs::kMbrCodeBytes> code{};
    for (usize i = 0; i < code.size(); ++i) {
        code[i] = static_cast<u8>(i * 7U + 3U);
    }
    for (auto _ : state) {
        auto id = dc::fs::identify_boot_code(code);
        benchmark::DoNotOptimize(id);
    }
}
BENCHMARK(BM_IdentifyBootCode)->Unit(benchmark::kMicrosecond);

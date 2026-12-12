// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Kodak Photo CD writer. Written from the clean-room description dub/clean-room/photo-cd-format.md
// (sections 2 and 6), without the source code of other Photo CD programs.

#include <deckcast/fs/photo_cd_writer.hpp>

#include <deckcast/fs/cd_sector.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace dc::fs {
namespace {

/// The first sector of each plain level.
constexpr std::array<u32, 3> kPlainSector{4, 23, 96};

/// The sectors that hold a copy of the attribute record of sector 0 in every pac.
constexpr std::array<u32, 3> kRecordCopies{3, 22, 95};

/// The first sector of the 4Base component, its line pointer sectors, its table and its stream.
constexpr u32 kFourBaseStart = 384;
constexpr u32 kFourBasePointers = 387;
constexpr u32 kFourBaseTable = 388;
constexpr u32 kFourBaseStream = 389;

/// The sectors after the 16Base start of its line pointers, its tables and its stream.
constexpr u32 kSixteenPointers = 10;
constexpr u32 kSixteenTables = 12;
constexpr u32 kSixteenStream = 14;

/// The byte offset of the information block.
constexpr usize kInfoBlock = 0x800;

/// The record types of the microcontroller-readable sectors.
constexpr u8 kRecordOverview = 4;
constexpr u8 kRecordAttributes = 5;
constexpr u8 kRecordPointers = 6;

/// The most data bytes of one microcontroller-readable record.
constexpr usize kRecordMaxData = 496;

/// The plane values of a row header.
constexpr u32 kPlaneLuma = 0;
constexpr u32 kPlaneC1 = 2;
constexpr u32 kPlaneC2 = 3;

/// Writes a big-endian 16-bit value.
void put16(std::span<u8> b, usize at, u32 v) noexcept {
    b[at] = static_cast<u8>(v >> 8U);
    b[at + 1] = static_cast<u8>(v);
}

/// Writes a big-endian 32-bit value.
void put32(std::span<u8> b, usize at, u32 v) noexcept {
    put16(b, at, v >> 16U);
    put16(b, at + 2, v & 0xFFFFU);
}

/// Writes text into a field, cut to the field and padded with spaces.
void put_text(std::span<u8> b, usize at, usize length, const std::string& text) noexcept {
    for (usize i = 0; i < length; ++i) {
        b[at + i] = i < text.size() ? static_cast<u8>(text[i]) : u8{' '};
    }
}

/// Writes one microcontroller-readable sector: 32 bytes 0xFF, then each logical byte four times:
/// the XOR and the 16-bit sum of the record, then the type, the part, the length and the data.
void put_record(std::span<u8> sector, u8 type, u8 part, std::span<const u8> data) {
    std::fill(sector.begin(), sector.begin() + 32, u8{0xFF});
    std::vector<u8> logical{0, 0, 0, 0, type, part, static_cast<u8>(data.size() >> 8U), static_cast<u8>(data.size())};
    logical.insert(logical.end(), data.begin(), data.end());
    u8 x = 0;
    u32 sum = 0;
    for (usize i = 4; i < logical.size(); ++i) {
        x = static_cast<u8>(x ^ logical[i]);
        sum += logical[i];
    }
    logical[0] = x;
    logical[2] = static_cast<u8>(sum >> 8U);
    logical[3] = static_cast<u8>(sum);
    for (usize i = 0; i < logical.size(); ++i) {
        std::fill_n(sector.begin() + static_cast<std::ptrdiff_t>(32 + 4 * i), 4, logical[i]);
    }
}

/// Writes data as records of 496 bytes at most, one record in each sector from first.
void put_records(std::span<u8> file, u32 first, u8 type, std::span<const u8> data) {
    u8 part = 0;
    for (usize at = 0; at < data.size(); at += kRecordMaxData, ++part) {
        const usize n = std::min(kRecordMaxData, data.size() - at);
        put_record(file.subspan(usize{first + part} * kPcdSectorBytes, kPcdSectorBytes), type, part,
                   data.subspan(at, n));
    }
}

/// Writes a plain level: for each pair of luma rows, the two luma rows, then one C1 row and one C2 row.
void put_plain(std::span<u8> file, u32 sector, const PcdPlanes& p) {
    u8* out = file.data() + usize{sector} * kPcdSectorBytes;
    for (u32 r = 0; r < p.height / 2; ++r) {
        std::memcpy(out, p.y.data() + usize{2 * r} * p.width, usize{p.width} * 2);
        out += usize{p.width} * 2;
        std::memcpy(out, p.c1.data() + usize{r} * p.chroma_width, p.chroma_width);
        out += p.chroma_width;
        std::memcpy(out, p.c2.data() + usize{r} * p.chroma_width, p.chroma_width);
        out += p.chroma_width;
    }
}

/// Gives a plane at half the size: the rounded mean of each 2 x 2 block.
std::vector<u8> halve(std::span<const u8> plane, u32 width, u32 height) {
    const u32 w = width / 2;
    const u32 h = height / 2;
    std::vector<u8> out(usize{w} * h);
    for (u32 y = 0; y < h; ++y) {
        const u8* a = plane.data() + usize{2 * y} * width;
        const u8* b = a + width;
        for (u32 x = 0; x < w; ++x) {
            const u32 sum = u32{a[2 * x]} + a[2 * x + 1] + b[2 * x] + b[2 * x + 1];
            out[usize{y} * w + x] = static_cast<u8>((sum + 2) >> 2U);
        }
    }
    return out;
}

/// Gives the planes of the next lower level.
PcdPlanes halve_planes(const PcdPlanes& p) {
    PcdPlanes out;
    out.width = p.width / 2;
    out.height = p.height / 2;
    out.chroma_width = p.chroma_width / 2;
    out.chroma_height = p.chroma_height / 2;
    out.y = halve(p.y, p.width, p.height);
    out.c1 = halve(p.c1, p.chroma_width, p.chroma_height);
    out.c2 = halve(p.c2, p.chroma_width, p.chroma_height);
    return out;
}

/// Tells if planes have the sizes of a level with 4:2:0 chroma.
bool has_size(const PcdPlanes& p, PcdLevel level, bool chroma) noexcept {
    const u32 w = pcd_width(level);
    const u32 h = pcd_height(level);
    if (p.width != w || p.height != h || p.y.size() != usize{w} * h) {
        return false;
    }
    if (!chroma) {
        return true;
    }
    const usize c = usize{w / 2} * (h / 2);
    return p.chroma_width == w / 2 && p.chroma_height == h / 2 && p.c1.size() == c && p.c2.size() == c;
}

/// Writes bits, the most significant bit of each byte first.
class BitWriter {
public:
    /// Adds the low count bits of value, the highest first.
    void put(u32 value, u32 count) {
        for (u32 i = count; i-- > 0;) {
            if ((bit_ & 7U) == 0) {
                bytes_.push_back(0);
            }
            if (((value >> i) & 1U) != 0) {
                bytes_.back() = static_cast<u8>(bytes_.back() | (0x80U >> (bit_ & 7U)));
            }
            ++bit_;
        }
    }

    /// Adds a sync (23 one bits and a zero bit) and a row header.
    void row(u32 plane, u32 number) {
        put(0xFFFFFEU, 24);
        put((plane << 14U) | (number << 1U), 16);
    }

    /// Gives the number of bits written.
    [[nodiscard]] u64 position() const noexcept { return bit_; }

    /// Gives the bytes; the last byte is padded with zero bits.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }

private:
    std::vector<u8> bytes_;
    u64 bit_{0};
};

/// Chooses the code of each residual: the table value nearest to the difference of a sample and
/// its prediction (-255 to 255). A tie takes the value of the smaller size.
class Quantizer {
public:
    /// Makes the choice for each difference.
    explicit Quantizer(const PcdHuffmanTable& table) : table_(&table) {
        for (int d = -255; d <= 255; ++d) {
            usize best = 0;
            for (usize i = 1; i < table.size(); ++i) {
                const int now = std::abs(d - table[i].value);
                const int old = std::abs(d - table[best].value);
                if (now < old || (now == old && std::abs(int{table[i].value}) < std::abs(int{table[best].value}))) {
                    best = i;
                }
            }
            choice_[static_cast<usize>(d + 255)] = static_cast<u16>(best);
        }
    }

    /// Codes one row: a code for each sample, and the reconstruction in place of the prediction.
    void code(BitWriter& bits, const u8* target, u8* prediction, u32 width) const {
        for (u32 x = 0; x < width; ++x) {
            const int d = int{target[x]} - int{prediction[x]};
            const PcdCode& c = (*table_)[choice_[static_cast<usize>(d + 255)]];
            bits.put(u32{c.bits} >> (16U - c.length), c.length);
            prediction[x] = static_cast<u8>(std::clamp(int{prediction[x]} + int{c.value}, 0, 255));
        }
    }

private:
    const PcdHuffmanTable* table_;
    std::array<u16, 511> choice_{};
};

/// Writes a table: the number of codes minus 1, then the length minus 1, the code and the value of each.
usize put_table(std::span<u8> file, usize at, const PcdHuffmanTable& table) {
    file[at++] = static_cast<u8>(table.size() - 1);
    for (const PcdCode& c : table) {
        file[at] = static_cast<u8>(c.length - 1);
        put16(file, at + 1, c.bits);
        file[at + 3] = static_cast<u8>(c.value);
        at += 4;
    }
    return at;
}

/// Gives the number of sectors that bytes fill.
u32 sectors_of(usize bytes) noexcept {
    return static_cast<u32>((bytes + kPcdSectorBytes - 1) / kPcdSectorBytes);
}

/// Gives the sector, from a component start, that holds a bit of a stream that starts at a sector.
u32 sector_of_bit(u64 bit, u32 stream_offset) noexcept {
    return stream_offset + static_cast<u32>(bit / 8 / kPcdSectorBytes);
}

/// Makes a table from value and code text pairs ("0110" is a 4-bit code).
PcdHuffmanTable table_of(std::initializer_list<std::pair<int, const char*>> codes) {
    PcdHuffmanTable t;
    for (const auto& [value, text] : codes) {
        PcdCode c;
        c.value = static_cast<s8>(value);
        c.length = static_cast<u8>(std::strlen(text));
        u32 bits = 0;
        for (u8 i = 0; i < c.length; ++i) {
            bits = (bits << 1U) | (text[i] == '1' ? 1U : 0U);
        }
        c.bits = static_cast<u16>(bits << (16U - c.length));
        t.push_back(c);
    }
    return t;
}

/// Gives the linear value of an sRGB code (0 to 255).
f64 srgb_linear(u8 code) noexcept {
    const f64 v = code / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

/// Gives the non-linear value of the PhotoYCC definition (the Rec. 709 curve).
f64 rec709(f64 v) noexcept {
    return v >= 0.018 ? 1.099 * std::pow(v, 0.45) - 0.099 : 4.5 * v;
}

/// Rounds half up and keeps a value in 0 to 255.
u8 to_code(f64 v) noexcept {
    return static_cast<u8>(std::clamp(std::floor(v + 0.5), 0.0, 255.0));
}

/// Gives the weights of a 1-D resample from n samples to m samples: for each output sample, its
/// first input sample and the weights of the input samples from there.
struct Weights {
    std::vector<u32> first;           ///< The first input sample of each output sample.
    std::vector<std::vector<f64>> w;  ///< The weights, which add up to 1.
};

/// Makes the weights: a box of the output footprint when the size gets smaller (an area mean), and
/// a linear interpolation between the two nearest samples when it gets larger.
Weights resample_weights(u32 n, u32 m) {
    Weights out;
    out.first.resize(m);
    out.w.resize(m);
    const f64 scale = static_cast<f64>(n) / static_cast<f64>(m);
    for (u32 i = 0; i < m; ++i) {
        if (scale > 1.0) {
            const f64 a = i * scale;
            const f64 b = a + scale;
            const auto lo = static_cast<u32>(std::floor(a));
            const u32 hi = std::min(n, static_cast<u32>(std::ceil(b)));
            out.first[i] = lo;
            for (u32 k = lo; k < hi; ++k) {
                const f64 cover = std::min(b, k + 1.0) - std::max(a, static_cast<f64>(k));
                out.w[i].push_back(cover / scale);
            }
        } else {
            const f64 c = std::clamp((i + 0.5) * scale - 0.5, 0.0, static_cast<f64>(n - 1));
            const auto lo = static_cast<u32>(std::floor(c));
            const f64 t = c - lo;
            out.first[i] = lo;
            out.w[i].push_back(1.0 - t);
            if (lo + 1 < n) {
                out.w[i].push_back(t);
            }
        }
    }
    return out;
}

}  // namespace

/// Builds the tables once from the code text of the clean-room note (appendix A).
const PcdTableSet& pcd_kodak_tables() {
    static const PcdTableSet tables = [] {
        PcdTableSet t;
        t[0] = table_of({{0, "00"},
                         {-1, "011"},
                         {1, "010"},
                         {-2, "101"},
                         {2, "110"},
                         {-3, "1000"},
                         {3, "1110"},
                         {-4, "10011"},
                         {4, "11110"},
                         {-5, "100101"},
                         {5, "111110"},
                         {-6, "1001000"},
                         {6, "1111110"},
                         {-8, "10010011"},
                         {8, "11111110"},
                         {-10, "100100100000"},
                         {10, "111111110000"},
                         {-12, "100100100001"},
                         {12, "111111110001"},
                         {-14, "100100100010"},
                         {14, "111111110010"},
                         {-16, "100100100011"},
                         {16, "111111110011"},
                         {-18, "100100100100"},
                         {18, "111111110100"},
                         {-20, "100100100101"},
                         {20, "111111110101"},
                         {-22, "100100100110"},
                         {22, "111111110110"},
                         {-24, "100100100111"},
                         {24, "111111110111"},
                         {-27, "100100101000"},
                         {27, "111111111000"},
                         {-30, "100100101001"},
                         {30, "111111111001"},
                         {-33, "100100101010"},
                         {33, "111111111010"},
                         {-36, "100100101011"},
                         {36, "111111111011"},
                         {-39, "100100101100"},
                         {39, "111111111100"},
                         {-42, "100100101101"},
                         {42, "111111111101"},
                         {-45, "100100101110"},
                         {45, "111111111110"},
                         {-48, "100100101111"}});
        t[1] = table_of({{0, "00"},
                         {-1, "010"},
                         {1, "011"},
                         {2, "100"},
                         {-2, "101"},
                         {3, "1101"},
                         {-3, "1110"},
                         {5, "11001"},
                         {-5, "11110"},
                         {7, "110001"},
                         {-7, "111110"},
                         {10, "1100001"},
                         {-10, "1111110"},
                         {13, "11000001"},
                         {-13, "11111110"},
                         {16, "110000001"},
                         {-16, "111111110"},
                         {19, "1100000001"},
                         {-19, "11111111101"},
                         {23, "11000000001"},
                         {-23, "11111111100"},
                         {27, "110000000001"},
                         {-27, "111111111101"},
                         {31, "110000000000"},
                         {-40, "111111111100"},
                         {43, "111111111110"}});
        t[2] = table_of({{0, "0"},
                         {-2, "110"},
                         {2, "1000"},
                         {3, "1001"},
                         {-3, "1010"},
                         {-5, "1011"},
                         {5, "11100"},
                         {7, "11101"},
                         {-7, "11110"},
                         {10, "1111101"},
                         {-10, "1111110"},
                         {13, "11111001"},
                         {-13, "11111110"},
                         {-16, "111111110"},
                         {16, "1111100001"},
                         {-19, "1111111110"},
                         {19, "11111000100"},
                         {22, "11111000101"},
                         {-22, "11111111110"},
                         {26, "11111000110"},
                         {-26, "11111000111"},
                         {30, "111110000001"},
                         {-30, "111110000011"},
                         {34, "111110000010"},
                         {-43, "111111111110"},
                         {47, "111110000000"}});
        t[3] = t[2];
        return t;
    }();
    return tables;
}

/// Checks the sizes, the bits and the prefix rule of each pair of codes.
Result<void> check_pcd_table(const PcdHuffmanTable& table) {
    if (table.empty() || table.size() > 256) {
        return fail(ErrorCode::invalid_argument, "A Photo CD Huffman table needs 1 to 256 codes");
    }
    for (usize i = 0; i < table.size(); ++i) {
        const PcdCode& a = table[i];
        if (a.length < 1 || a.length > 16) {
            return fail(ErrorCode::invalid_argument, "A Photo CD code needs 1 to 16 bits");
        }
        const u32 mask = (0xFFFFU << (16U - a.length)) & 0xFFFFU;
        if ((a.bits & ~mask & 0xFFFFU) != 0) {
            return fail(ErrorCode::invalid_argument, "A Photo CD code has bits after its length");
        }
        if (a.bits == mask) {
            return fail(ErrorCode::invalid_argument, "A Photo CD code has only one bits");
        }
        for (usize j = i + 1; j < table.size(); ++j) {
            const PcdCode& b = table[j];
            if (a.value == b.value) {
                return fail(ErrorCode::invalid_argument, "Two Photo CD codes have the same value");
            }
            const u8 shorter = std::min(a.length, b.length);
            const u32 m = (0xFFFFU << (16U - shorter)) & 0xFFFFU;
            if ((a.bits & m) == (b.bits & m)) {
                return fail(ErrorCode::invalid_argument, "A Photo CD code is the start of another code");
            }
        }
    }
    return {};
}

/// Halves the planes down to Base/16, keeping each level.
Result<PcdPyramid> make_pcd_pyramid(const PcdPlanes& planes) {
    PcdPyramid out;
    PcdPlanes base;
    if (has_size(planes, PcdLevel::sixteen_base, true)) {
        out.sixteen = planes;
        PcdPlanes four;
        four.width = 1536;
        four.height = 1024;
        four.y = halve(planes.y, planes.width, planes.height);
        base = halve_planes(planes);
        base = halve_planes(base);
        out.four = std::move(four);
    } else if (has_size(planes, PcdLevel::four_base, true)) {
        PcdPlanes four;
        four.width = 1536;
        four.height = 1024;
        four.y = planes.y;
        base.width = 768;
        base.height = 512;
        base.chroma_width = 384;
        base.chroma_height = 256;
        base.y = halve(planes.y, planes.width, planes.height);
        base.c1 = halve(planes.c1, planes.chroma_width, planes.chroma_height);
        base.c2 = halve(planes.c2, planes.chroma_width, planes.chroma_height);
        out.four = std::move(four);
    } else if (has_size(planes, PcdLevel::base, true)) {
        base = planes;
    } else {
        return fail(ErrorCode::invalid_argument, "The planes are not at Base, 4Base or 16Base with 4:2:0 chroma");
    }
    out.plain[1] = halve_planes(base);
    out.plain[0] = halve_planes(out.plain[1]);
    out.plain[2] = std::move(base);
    return out;
}

/// Lays out the sectors of section 2.1: the records, the information block, the attribute blocks,
/// the plain levels, then the 4Base and 16Base components with their pointers, tables and streams.
Result<ImagePacResult> encode_image_pac(const PcdPyramid& pyramid, const ImagePacOptions& options) {
    if (options.rotation > 3) {
        return fail(ErrorCode::invalid_argument, "The rotation code must be 0 to 3");
    }
    for (usize i = 0; i < 3; ++i) {
        if (!has_size(pyramid.plain[i], static_cast<PcdLevel>(i), true)) {
            return fail(ErrorCode::invalid_argument, "A plain level of the pyramid has the wrong size");
        }
    }
    if (pyramid.sixteen && !pyramid.four) {
        return fail(ErrorCode::invalid_argument, "A pyramid with 16Base needs 4Base");
    }
    if (pyramid.four && !has_size(*pyramid.four, PcdLevel::four_base, false)) {
        return fail(ErrorCode::invalid_argument, "The 4Base luma has the wrong size");
    }
    if (pyramid.sixteen && !has_size(*pyramid.sixteen, PcdLevel::sixteen_base, true)) {
        return fail(ErrorCode::invalid_argument, "The 16Base planes have the wrong size");
    }
    const PcdTableSet& tables = options.tables ? *options.tables : pcd_kodak_tables();
    for (const auto& t : tables) {
        if (auto r = check_pcd_table(t); !r.ok()) {
            return r.error();
        }
    }

    ImagePacResult result;
    result.top = pyramid.sixteen ? PcdLevel::sixteen_base : pyramid.four ? PcdLevel::four_base : PcdLevel::base;
    const u32 top_code = result.top == PcdLevel::sixteen_base ? 2U : result.top == PcdLevel::four_base ? 1U : 0U;
    result.attributes = static_cast<u8>(options.rotation | (top_code << 2U));

    // The 4Base stream, from the Base luma and the 4Base target.
    std::vector<u8> four_pointers;
    std::vector<u8> four_stream;
    std::vector<u8> four_recon;
    if (pyramid.four) {
        four_recon = pcd_upsample(pyramid.plain[2].y, 768, 512);
        const Quantizer q(tables[0]);
        BitWriter bits;
        four_pointers.assign(512, 0);
        for (u32 r = 0; r < 1024; ++r) {
            if (r % 4 == 0) {
                put16(four_pointers, usize{r / 4} * 2,
                      sector_of_bit(bits.position(), kFourBaseStream - kFourBaseStart));
            }
            bits.row(kPlaneLuma, r);
            q.code(bits, pyramid.four->y.data() + usize{r} * 1536, four_recon.data() + usize{r} * 1536, 1536);
        }
        bits.row(kPlaneLuma, 1024);
        four_stream = bits.bytes();
    }
    const u32 e4 = pyramid.four ? kFourBaseStream + sectors_of(four_stream.size()) : kFourBaseStart;

    // The 16Base stream, from the 4Base reconstruction and the Base chroma.
    std::vector<u8> sixteen_pointers;
    std::vector<u8> sixteen_stream;
    if (pyramid.sixteen) {
        const auto& t = *pyramid.sixteen;
        std::vector<u8> y = pcd_upsample(four_recon, 1536, 1024);
        std::vector<u8> c1 = pcd_upsample(pcd_upsample(pyramid.plain[2].c1, 384, 256), 768, 512);
        std::vector<u8> c2 = pcd_upsample(pcd_upsample(pyramid.plain[2].c2, 384, 256), 768, 512);
        const Quantizer ql(tables[1]);
        const Quantizer q1(tables[2]);
        const Quantizer q2(tables[3]);
        BitWriter bits;
        sixteen_pointers.assign(4096, 0);
        for (u32 r = 0; r < 2048; ++r) {
            if (r % 2 == 0) {
                put16(sixteen_pointers, usize{r / 2} * 4, sector_of_bit(bits.position(), kSixteenStream));
            }
            bits.row(kPlaneLuma, r);
            ql.code(bits, t.y.data() + usize{r} * 3072, y.data() + usize{r} * 3072, 3072);
        }
        for (u32 r = 0; r < 1024; ++r) {
            put16(sixteen_pointers, usize{r} * 4 + 2, sector_of_bit(bits.position(), kSixteenStream));
            bits.row(kPlaneC1, 2 * r);
            q1.code(bits, t.c1.data() + usize{r} * 1536, c1.data() + usize{r} * 1536, 1536);
            bits.row(kPlaneC2, 2 * r);
            q2.code(bits, t.c2.data() + usize{r} * 1536, c2.data() + usize{r} * 1536, 1536);
        }
        bits.row(kPlaneC2, 2048);
        sixteen_stream = bits.bytes();
    }
    const u32 e16 = pyramid.sixteen ? e4 + kSixteenStream + sectors_of(sixteen_stream.size()) : e4;

    std::vector<u8>& file = result.bytes;
    file.assign(usize{e16} * kPcdSectorBytes, 0);
    const std::span<u8> f(file);

    // The attribute block, in its record and in each of the five slots.
    std::array<u8, 10> attr{};
    attr[2] = result.attributes;
    put16(attr, 3, e4);
    put16(attr, 5, e16);
    attr[9] = 1;
    put_record(f.first(kPcdSectorBytes), kRecordAttributes, 0, attr);
    for (const u32 s : kRecordCopies) {
        std::memcpy(file.data() + usize{s} * kPcdSectorBytes, file.data(), kPcdSectorBytes);
    }
    for (usize slot = 0; slot < 5; ++slot) {
        std::memcpy(file.data() + 0xE00 + slot * 0x200, attr.data(), attr.size());
    }

    // The information block.
    auto ipi = f.subspan(kInfoBlock, 1536);
    std::memcpy(ipi.data(), "PCD_IPI", 7);
    ipi[7] = 0;
    ipi[8] = 6;
    ipi[9] = 0xFF;
    ipi[10] = 0xFF;
    ipi[11] = 1;
    ipi[12] = 0;
    put32(ipi, 13, options.scanned ? static_cast<u32>(*options.scanned) : 0xFFFFFFFFU);
    put32(ipi, 17, options.modified ? static_cast<u32>(*options.modified) : 0xFFFFFFFFU);
    ipi[21] = options.medium;
    put_text(ipi, 22, 20, options.product);
    put_text(ipi, 42, 20, options.scanner_vendor);
    put_text(ipi, 62, 16, options.scanner_product);
    put_text(ipi, 78, 4, "");
    put_text(ipi, 82, 8, "");
    put_text(ipi, 90, 20, "");
    put_text(ipi, 112, 20, options.workstation);
    ipi[132] = 1;
    std::fill_n(ipi.begin() + 133, 32 + 60, u8{0xFF});
    ipi[331] = 0xFF;

    for (usize i = 0; i < 3; ++i) {
        put_plain(f, kPlainSector[i], pyramid.plain[i]);
    }

    if (pyramid.four) {
        std::memcpy(file.data() + usize{kFourBaseStart} * kPcdSectorBytes, file.data(), kPcdSectorBytes);
        put_records(f, kFourBaseStart + 1, kRecordPointers, four_pointers);
        std::memcpy(file.data() + usize{kFourBasePointers} * kPcdSectorBytes, four_pointers.data(),
                    four_pointers.size());
        (void)put_table(f, usize{kFourBaseTable} * kPcdSectorBytes, tables[0]);
        std::memcpy(file.data() + usize{kFourBaseStream} * kPcdSectorBytes, four_stream.data(), four_stream.size());
    }
    if (pyramid.sixteen) {
        std::memcpy(file.data() + usize{e4} * kPcdSectorBytes, file.data(), kPcdSectorBytes);
        put_records(f, e4 + 1, kRecordPointers, sixteen_pointers);
        std::memcpy(file.data() + usize{e4 + kSixteenPointers} * kPcdSectorBytes, sixteen_pointers.data(),
                    sixteen_pointers.size());
        usize at = usize{e4 + kSixteenTables} * kPcdSectorBytes;
        for (usize i = 1; i < 4; ++i) {
            at = put_table(f, at, tables[i]);
        }
        std::memcpy(file.data() + usize{e4 + kSixteenStream} * kPcdSectorBytes, sixteen_stream.data(),
                    sixteen_stream.size());
    }
    return result;
}

/// Turns a portrait picture, scales it into the frame and centres it on black.
PcdFitted fit_pcd_picture(const PcdRgb& upright, PcdLevel level) {
    PcdFitted out;
    PcdRgb source = upright;
    if (upright.height > upright.width) {
        source = rotate_rgb(upright, 3);
        out.rotation = 1;
    }
    const u32 fw = pcd_width(level);
    const u32 fh = pcd_height(level);
    out.picture.width = fw;
    out.picture.height = fh;
    out.picture.rgb.assign(usize{fw} * fh * 3, 0);
    if (source.width == 0 || source.height == 0) {
        return out;
    }
    const f64 scale = std::min(static_cast<f64>(fw) / source.width, static_cast<f64>(fh) / source.height);
    const u32 w = std::clamp(static_cast<u32>(std::lround(source.width * scale)), 1U, fw);
    const u32 h = std::clamp(static_cast<u32>(std::lround(source.height * scale)), 1U, fh);
    const PcdRgb scaled = resize_rgb(source, w, h);
    const u32 x0 = (fw - w) / 2;
    const u32 y0 = (fh - h) / 2;
    for (u32 y = 0; y < h; ++y) {
        std::memcpy(out.picture.rgb.data() + (usize{y0 + y} * fw + x0) * 3, scaled.rgb.data() + usize{y} * w * 3,
                    usize{w} * 3);
    }
    return out;
}

/// Resamples the rows, then the columns, with the weights of each direction.
PcdRgb resize_rgb(const PcdRgb& picture, u32 width, u32 height) {
    PcdRgb out;
    out.width = width;
    out.height = height;
    out.rgb.assign(usize{width} * height * 3, 0);
    if (picture.width == 0 || picture.height == 0 || width == 0 || height == 0) {
        return out;
    }
    const Weights wx = resample_weights(picture.width, width);
    const Weights wy = resample_weights(picture.height, height);
    std::vector<f64> rows(usize{width} * picture.height * 3);
    for (u32 y = 0; y < picture.height; ++y) {
        const u8* in = picture.rgb.data() + usize{y} * picture.width * 3;
        f64* o = rows.data() + usize{y} * width * 3;
        for (u32 x = 0; x < width; ++x) {
            f64 acc[3] = {0, 0, 0};
            for (usize k = 0; k < wx.w[x].size(); ++k) {
                const u8* p = in + (usize{wx.first[x]} + k) * 3;
                for (usize c = 0; c < 3; ++c) {
                    acc[c] += wx.w[x][k] * p[c];
                }
            }
            for (usize c = 0; c < 3; ++c) {
                o[usize{x} * 3 + c] = acc[c];
            }
        }
    }
    for (u32 y = 0; y < height; ++y) {
        u8* o = out.rgb.data() + usize{y} * width * 3;
        for (usize i = 0; i < usize{width} * 3; ++i) {
            f64 acc = 0;
            for (usize k = 0; k < wy.w[y].size(); ++k) {
                acc += wy.w[y][k] * rows[(usize{wy.first[y]} + k) * width * 3 + i];
            }
            o[i] = to_code(acc);
        }
    }
    return out;
}

/// Converts each pixel to Y, C1 and C2, then takes the mean of each 2 x 2 block of the chroma.
PcdPlanes rgb_to_ycc(const PcdRgb& picture, PcdColor color) {
    PcdPlanes out;
    out.width = picture.width;
    out.height = picture.height;
    out.chroma_width = picture.width / 2;
    out.chroma_height = picture.height / 2;
    const usize pixels = usize{picture.width} * picture.height;
    out.y.resize(pixels);
    std::vector<u8> c1(pixels);
    std::vector<u8> c2(pixels);
    for (usize i = 0; i < pixels && i * 3 + 2 < picture.rgb.size(); ++i) {
        const u8* p = picture.rgb.data() + i * 3;
        if (color == PcdColor::kodak) {
            const f64 l = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
            out.y[i] = to_code(l / 1.3584);
            c1[i] = to_code((p[2] - l) / 2.2179 + 156.0);
            c2[i] = to_code((p[0] - l) / 1.8215 + 137.0);
        } else {
            const f64 r = rec709(srgb_linear(p[0]));
            const f64 g = rec709(srgb_linear(p[1]));
            const f64 b = rec709(srgb_linear(p[2]));
            const f64 yp = 0.299 * r + 0.587 * g + 0.114 * b;
            out.y[i] = to_code(255.0 / 1.402 * yp);
            c1[i] = to_code(111.40 * (b - yp) + 156.0);
            c2[i] = to_code(135.64 * (r - yp) + 137.0);
        }
    }
    out.c1 = halve(c1, picture.width, picture.height);
    out.c2 = halve(c2, picture.width, picture.height);
    return out;
}

/// Fits the picture, converts it at the level size, and encodes all levels.
Result<ImagePacResult> make_image_pac(const PcdRgb& upright, const ImagePacOptions& options, PcdLevel level,
                                      PcdColor color) {
    if (level != PcdLevel::base && level != PcdLevel::four_base && level != PcdLevel::sixteen_base) {
        return fail(ErrorCode::invalid_argument, "An Image Pac goes up to Base, 4Base or 16Base");
    }
    const PcdFitted fitted = fit_pcd_picture(upright, level);
    auto pyramid = make_pcd_pyramid(rgb_to_ycc(fitted.picture, color));
    if (!pyramid.ok()) {
        return pyramid.error();
    }
    ImagePacOptions o = options;
    o.rotation = fitted.rotation;
    return encode_image_pac(pyramid.value(), o);
}

/// Writes the fields of section 1.3, with the values of the sample disc where their meaning is not known.
std::vector<u8> make_info_pcd(const std::string& serial, s64 created, s64 modified,
                              std::span<const PcdInfoEntry> images, u32 session_end) {
    std::vector<u8> out(0x6A + 6 * images.size(), 0);
    const std::span<u8> b(out);
    std::memcpy(out.data(), "PHOTO_CD", 8);
    b[8] = 0;
    b[9] = 6;
    put_text(b, 0x0A, 12, serial);
    put32(b, 0x16, static_cast<u32>(created));
    put32(b, 0x1A, static_cast<u32>(modified));
    put16(b, 0x1E, static_cast<u32>(images.size()));
    const u32 address = session_end + 150;
    auto bcd = [](u32 v) { return static_cast<u8>(((v / 10) << 4U) | (v % 10)); };
    const std::array<u8, 3> msf{bcd(address / 75 / 60), bcd(address / 75 % 60), bcd(address % 75)};
    b[0x20] = 0x01;
    b[0x21] = 0x22;
    std::memcpy(out.data() + 0x22, msf.data(), 3);
    b[0x25] = 0x01;
    put16(b, 0x26, static_cast<u32>(images.size()));
    std::memcpy(out.data() + 0x2B, msf.data(), 3);
    put_text(b, 0x2E, 56, "");
    b[0x52] = '0';
    put32(b, 0x66, static_cast<u32>(created));
    for (usize i = 0; i < images.size(); ++i) {
        put32(b, 0x6A + 6 * i, images[i].sector);
        b[0x6E + 6 * i] = images[i].attributes;
        b[0x6F + 6 * i] = 0x01;
    }
    return out;
}

/// Writes the header, the overview record, three empty records and the thumbnail of each pac.
Result<std::vector<u8>> make_overview_pcd(std::span<const std::vector<u8>> pacs) {
    std::vector<u8> out((5 + 18 * pacs.size()) * kPcdSectorBytes, 0);
    const std::span<u8> b(out);
    std::memcpy(out.data(), "PCD_OPA", 7);
    b[7] = 0;
    b[8] = 6;
    put16(b, 0x0A, static_cast<u32>(pacs.size()));
    for (usize i = 0; i < pacs.size(); ++i) {
        auto info = read_image_pac_info(pacs[i]);
        if (!info.ok()) {
            return info.error();
        }
        if (pacs[i].size() < 22 * kPcdSectorBytes) {
            return fail(ErrorCode::parse, "The Image Pac is too short for its Base/16 level");
        }
        if (0x0C + i < kPcdSectorBytes) {
            b[0x0C + i] = info.value().rotation;
        }
        std::memcpy(out.data() + (5 + 18 * i) * kPcdSectorBytes, pacs[i].data() + 4 * kPcdSectorBytes,
                    18 * kPcdSectorBytes);
    }
    const std::array<u8, 9> record{0, 0, static_cast<u8>(pacs.size()), 0x40, 0, 5, 0, 0x15, 0};
    put_record(b.subspan(kPcdSectorBytes, kPcdSectorBytes), kRecordOverview, 0, record);
    for (usize s = 2; s < 5; ++s) {
        std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(s * kPcdSectorBytes), 32, u8{0xFF});
    }
    return out;
}

/// Changes days since 1970-01-01 into a civil date, with the proleptic Gregorian calendar.
DateTime utc_date(s64 seconds) noexcept {
    s64 days = seconds / 86400;
    s64 rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    // The era is a cycle of 400 years (146097 days) from 0000-03-01.
    const s64 z = days + 719468;
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    DateTime d;
    d.year = static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0));
    d.month = static_cast<int>(month);
    d.day = static_cast<int>(day);
    d.hour = static_cast<int>(rest / 3600);
    d.minute = static_cast<int>(rest / 60 % 60);
    d.second = static_cast<int>(rest % 60);
    return d;
}

/// Reads the head of each Image Pac for OVERVIEW.PCD and its attribute byte, adds the files to an
/// ISO 9660 builder, plans the volume to find the sector of each Image Pac, makes INFO.PCD, and
/// then builds the volume through a Mode 2 Form 1 sink.
Result<PhotoCdDiscResult> write_photo_cd_disc(std::span<const PcdDiscImage> images, const PhotoCdDiscOptions& options,
                                              BlockSink& raw) {
    if (raw.block_size() != kRawSectorBytes) {
        return fail(ErrorCode::invalid_argument, "A Photo CD needs a sink with 2352-byte blocks");
    }
    if (images.empty() || images.size() > 9999) {
        return fail(ErrorCode::invalid_argument, "A Photo CD holds 1 to 9999 pictures");
    }
    constexpr usize kHeadBytes = 22 * kPcdSectorBytes;
    std::vector<std::vector<u8>> heads;
    std::vector<u8> attributes;
    for (const PcdDiscImage& image : images) {
        if (!image.read || image.size < kPcdBasePacBytes || image.size % kPcdSectorBytes != 0) {
            return fail(ErrorCode::invalid_argument, "An Image Pac has a bad size or no reader");
        }
        std::vector<u8> head(kHeadBytes);
        if (auto ok = image.read(0, head); !ok.ok()) {
            return ok.error();
        }
        if (auto info = read_image_pac_info(head); !info.ok()) {
            return info.error();
        }
        attributes.push_back(head[0xE02]);
        heads.push_back(std::move(head));
    }
    auto overview = make_overview_pcd(heads);
    if (!overview.ok()) {
        return overview.error();
    }
    heads.clear();

    const DateTime date = options.date.value_or(utc_date(options.created));
    const u64 info_size = 0x6A + 6 * images.size();
    // INFO.PCD is made after the plan; the reader reads it from a shared buffer.
    auto info = std::make_shared<std::vector<u8>>();
    IsoBuilder builder;
    if (auto ok = builder.add_folder("/CDI", date); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = builder.add_file("/PHOTO_CD/INFO.PCD", info_size, date,
                                   [info](u64 offset, std::span<u8> out) -> Result<void> {
                                       if (offset + out.size() > info->size()) {
                                           return Error{ErrorCode::internal, "INFO.PCD is not ready."};
                                       }
                                       std::memcpy(out.data(), info->data() + offset, out.size());
                                       return {};
                                   });
        !ok.ok()) {
        return ok.error();
    }
    const u64 overview_size = overview.value().size();
    if (auto ok =
            builder.add_file("/PHOTO_CD/OVERVIEW.PCD", overview_size, date, bytes_reader(std::move(overview.value())));
        !ok.ok()) {
        return ok.error();
    }
    for (usize i = 0; i < images.size(); ++i) {
        std::array<char, 40> name{};
        std::snprintf(name.data(), name.size(), "/PHOTO_CD/IMAGES/IMG%04u.PCD", static_cast<unsigned>(i + 1));
        if (auto ok = builder.add_file(name.data(), images[i].size, date, images[i].read); !ok.ok()) {
            return ok.error();
        }
    }

    for (const PcdCdiFile& file : options.cdi_files) {
        if (!file.read || file.name.empty() || file.name.find('/') != std::string::npos) {
            return fail(ErrorCode::invalid_argument, "A CDI file has a bad name or no reader");
        }
        if (auto ok = builder.add_file("/CDI/" + file.name, file.size, date, file.read); !ok.ok()) {
            return ok.error();
        }
    }

    IsoBuildOptions iso;
    iso.header.label = options.label;
    iso.header.application = options.application;
    iso.header.system = options.system;
    iso.header.created = date;
    iso.header.modified = date;
    iso.level = 1;
    iso.joliet = false;
    iso.xa = true;
    iso.path_table_blocks = 2;
    auto plan = builder.plan(iso);
    if (!plan.ok()) {
        return plan.error();
    }
    PhotoCdDiscResult result;
    result.sectors = plan.value().blocks;
    if (result.sectors > 0xFFFFFFFFULL - kSectorAddressOffset) {
        return fail(ErrorCode::unsupported, "The Photo CD is too large");
    }
    for (const IsoFileBlock& file : plan.value().file_blocks) {
        if (file.path.starts_with("/PHOTO_CD/IMAGES/")) {
            result.images.push_back({static_cast<u32>(file.block), attributes[result.images.size()]});
        }
    }
    *info = make_info_pcd(options.serial, options.created, options.created, result.images,
                          static_cast<u32>(result.sectors));

    Mode2Form1Sink sink(raw, 0, plan.value().record_ends);
    auto built = builder.build(sink, iso);
    if (!built.ok()) {
        return built.error();
    }
    return result;
}

}  // namespace dc::fs

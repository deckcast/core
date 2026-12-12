// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Kodak Photo CD. Written from the clean-room description dub/clean-room/photo-cd-format.md
// (Kodak bulletins PCD045 and PCD042, and an analysis of real disc data), without the source code
// of other Photo CD readers.

#include <deckcast/fs/photo_cd.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace dc::fs {
namespace {

/// The first sector of each plain level.
constexpr u32 kBase16Sector = 4;
constexpr u32 kBase4Sector = 23;
constexpr u32 kBaseSector = 96;

/// The sectors of the 4Base Huffman table and of the start of the 4Base bit stream.
constexpr u32 kFourBaseTableSector = 388;
constexpr u32 kFourBaseStreamSector = 389;

/// The sectors after the 16Base start of the 16Base Huffman tables and of the bit stream.
constexpr u32 kSixteenBaseTableOffset = 12;
constexpr u32 kSixteenBaseStreamOffset = 14;

/// The byte offset of the information block and of the first attribute block.
constexpr usize kInfoBlock = 0x800;
constexpr usize kAttributeBlock = 0xE00;

/// The plane values of a row header.
constexpr u32 kPlaneLuma = 0;
constexpr u32 kPlaneC1 = 2;
constexpr u32 kPlaneC2 = 3;

/// Reads a big-endian 16-bit value.
u32 be16(std::span<const u8> b, usize at) noexcept {
    return (u32{b[at]} << 8U) | u32{b[at + 1]};
}

/// Reads a big-endian 32-bit value.
u32 be32(std::span<const u8> b, usize at) noexcept {
    return (u32{b[at]} << 24U) | (u32{b[at + 1]} << 16U) | (u32{b[at + 2]} << 8U) | u32{b[at + 3]};
}

/// Gives a text field without the trailing spaces, zeros and 0xFF bytes.
std::string text_field(std::span<const u8> b, usize at, usize length) {
    std::string out(reinterpret_cast<const char*>(b.data() + at), length);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\0' || static_cast<u8>(out.back()) == 0xFF)) {
        out.pop_back();
    }
    return out;
}

/// Gives a time field, or nothing when it is 0xFFFFFFFF (not given).
std::optional<s64> time_field(std::span<const u8> b, usize at) noexcept {
    const u32 v = be32(b, at);
    if (v == 0xFFFFFFFFU) {
        return std::nullopt;
    }
    return static_cast<s64>(v);
}

/// Reads a plain level: for each pair of luma rows, the two luma rows, then one C1 row and one C2 row.
PcdPlanes read_plain(std::span<const u8> pac, u32 sector, u32 width, u32 height) {
    PcdPlanes p;
    p.width = width;
    p.height = height;
    p.chroma_width = width / 2;
    p.chroma_height = height / 2;
    p.y.resize(usize{width} * height);
    p.c1.resize(usize{p.chroma_width} * p.chroma_height);
    p.c2.resize(p.c1.size());
    const u8* in = pac.data() + usize{sector} * kPcdSectorBytes;
    for (u32 r = 0; r < height / 2; ++r) {
        std::memcpy(p.y.data() + usize{2 * r} * width, in, usize{width} * 2);
        in += usize{width} * 2;
        std::memcpy(p.c1.data() + usize{r} * p.chroma_width, in, p.chroma_width);
        in += p.chroma_width;
        std::memcpy(p.c2.data() + usize{r} * p.chroma_width, in, p.chroma_width);
        in += p.chroma_width;
    }
    return p;
}

/// A Huffman table as a look-up on the next 16 bits: the code length (0 for no code) and the value.
struct HuffmanTable {
    std::vector<u8> length = std::vector<u8>(65536, 0);  ///< The code length of each 16-bit look-ahead.
    std::vector<s8> value = std::vector<s8>(65536, 0);   ///< The value of each 16-bit look-ahead.
};

/// Reads one Huffman table at a byte offset, and moves the offset past it.
Result<HuffmanTable> read_table(std::span<const u8> pac, usize& at) {
    if (at >= pac.size()) {
        return fail(ErrorCode::parse, "The Image Pac ends before a Huffman table");
    }
    const usize entries = usize{pac[at]} + 1;
    if (at + 1 + entries * 4 > pac.size()) {
        return fail(ErrorCode::parse, "The Image Pac ends inside a Huffman table");
    }
    HuffmanTable table;
    for (usize e = 0; e < entries; ++e) {
        const usize o = at + 1 + e * 4;
        const u32 length = u32{pac[o]} + 1;
        if (length > 16) {
            return fail(ErrorCode::parse, "A Huffman code of the Image Pac is longer than 16 bits");
        }
        const u32 code = be16(pac, o + 1) & ~((1U << (16 - length)) - 1U);
        const u32 span = 1U << (16 - length);
        for (u32 k = 0; k < span; ++k) {
            if (table.length[code + k] == 0) {
                table.length[code + k] = static_cast<u8>(length);
                table.value[code + k] = static_cast<s8>(pac[o + 3]);
            }
        }
    }
    at += 1 + entries * 4;
    return table;
}

/// Reads bits from the most significant bit of each byte first.
class BitReader {
public:
    /// Reads bits of data from bit start, up to bit limit.
    BitReader(std::span<const u8> data, u64 start, u64 limit) noexcept
        : data_(data), pos_(start), limit_(std::min<u64>(limit, u64{data.size()} * 8)) {}

    /// Tells if bits are left.
    [[nodiscard]] bool more() const noexcept { return pos_ < limit_; }

    /// Gives the next 16 bits without using them; bits past the end are 0.
    [[nodiscard]] u32 peek16() const noexcept {
        const u64 byte = pos_ >> 3U;
        u32 bits = 0;
        for (u64 i = 0; i < 3; ++i) {
            bits = (bits << 8U) | (byte + i < data_.size() ? u32{data_[static_cast<usize>(byte + i)]} : 0U);
        }
        return (bits >> (8U - static_cast<u32>(pos_ & 7U))) & 0xFFFFU;
    }

    /// Uses bits.
    void skip(u32 bits) noexcept { pos_ += bits; }

    /// Finds the next sync (23 one bits and a zero bit) and moves past it. Gives false at the end.
    bool sync() noexcept {
        u32 ones = 0;
        while (pos_ < limit_) {
            const bool bit = ((data_[static_cast<usize>(pos_ >> 3U)] >> (7U - static_cast<u32>(pos_ & 7U))) & 1U) != 0;
            ++pos_;
            if (bit) {
                ++ones;
            } else if (ones >= 23) {
                return true;
            } else {
                ones = 0;
            }
        }
        return false;
    }

private:
    std::span<const u8> data_;
    u64 pos_;
    u64 limit_;
};

/// One plane that coded rows change: its samples, its width and height, and its Huffman table.
struct CodedPlane {
    std::vector<u8>* samples{nullptr};   ///< The prediction, then the result.
    u32 width{0};                        ///< The samples in a row.
    u32 height{0};                       ///< The rows.
    const HuffmanTable* table{nullptr};  ///< The table of the plane.
    u32 row_divisor{1};                  ///< The header row number divided by this gives the row.
};

/// Decodes the coded rows of a component and adds them to the planes. Each row is a sync, a 16-bit
/// header (plane in bits 15 and 14, row number in bits 13 to 1) and one code for each sample. Gives
/// the number of rows that were added.
usize add_rows(std::span<const u8> pac, u64 start_bit, u64 limit_bit, u32 luma_height,
               const std::array<CodedPlane, 4>& planes) {
    BitReader bits(pac, start_bit, limit_bit);
    std::vector<s8> row(4096);
    usize added = 0;
    while (bits.sync()) {
        const u32 header = bits.peek16();
        bits.skip(16);
        const u32 plane_code = header >> 14U;
        const u32 number = (header >> 1U) & 0x1FFFU;
        if (number >= luma_height) {
            break;  // The end marker.
        }
        const CodedPlane& plane = planes[plane_code];
        if (plane.samples == nullptr || plane.table == nullptr) {
            continue;
        }
        const u32 r = number / plane.row_divisor;
        if (r >= plane.height) {
            continue;
        }
        bool ok = true;
        for (u32 i = 0; i < plane.width; ++i) {
            const u32 look = bits.peek16();
            const u8 length = plane.table->length[look];
            if (length == 0) {
                ok = false;  // Not a code: the row is damaged. The next sync starts a new row.
                break;
            }
            row[i] = plane.table->value[look];
            bits.skip(length);
        }
        if (!ok) {
            continue;
        }
        u8* out = plane.samples->data() + usize{r} * plane.width;
        for (u32 i = 0; i < plane.width; ++i) {
            out[i] = static_cast<u8>(std::clamp(int{out[i]} + int{row[i]}, 0, 255));
        }
        ++added;
    }
    return added;
}

/// Rounds a colour value half up and keeps it in 0 to 255.
u8 to_byte(f64 v) noexcept {
    return static_cast<u8>(std::clamp(std::floor(v + 0.5), 0.0, 255.0));
}

/// Gives the linear value of a non-linear PhotoYCC component (the inverse of the Rec. 709 curve, made odd).
f64 linear(f64 v) noexcept {
    if (v >= 0.081) {
        return std::pow((v + 0.099) / 1.099, 1.0 / 0.45);
    }
    if (v > -0.081) {
        return v / 4.5;
    }
    return -std::pow((-v + 0.099) / 1.099, 1.0 / 0.45);
}

/// Gives the sRGB code of a linear value, clipped to 0 to 1.
u8 srgb_byte(f64 v) noexcept {
    v = std::clamp(v, 0.0, 1.0);
    const f64 e = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    return to_byte(e * 255.0);
}

/// Tells if two names are the same without regard to case.
bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

/// Finds an entry of a list by name, without regard to case.
const Entry* find_name(const std::vector<Entry>& list, std::string_view name, bool folder) {
    for (const auto& e : list) {
        if (e.folder == folder && same_name(e.name, name)) {
            return &e;
        }
    }
    return nullptr;
}

}  // namespace

/// Names each level as Kodak does.
const char* to_string(PcdLevel level) noexcept {
    switch (level) {
        case PcdLevel::base16: return "Base/16";
        case PcdLevel::base4: return "Base/4";
        case PcdLevel::base: return "Base";
        case PcdLevel::four_base: return "4Base";
        case PcdLevel::sixteen_base: return "16Base";
    }
    return "?";
}

/// Gives 192 for Base/16 and doubles it for each level up.
u32 pcd_width(PcdLevel level) noexcept {
    return 192U << static_cast<u32>(level);
}

/// Gives 128 for Base/16 and doubles it for each level up.
u32 pcd_height(PcdLevel level) noexcept {
    return 128U << static_cast<u32>(level);
}

/// Checks the signature, then reads the information block and the first attribute block.
Result<ImagePacInfo> read_image_pac_info(std::span<const u8> pac) {
    if (pac.size() < 3 * kPcdSectorBytes) {
        return fail(ErrorCode::parse, "The file is too short for an Image Pac");
    }
    if (std::memcmp(pac.data() + kInfoBlock, "PCD_IPI", 7) != 0) {
        return fail(ErrorCode::parse, "The file is not a Photo CD Image Pac (no PCD_IPI)");
    }
    const auto ipi = pac.subspan(kInfoBlock, 1536);
    ImagePacInfo info;
    info.version_major = ipi[7];
    info.version_minor = ipi[8];
    info.scanned = time_field(ipi, 13);
    info.modified = time_field(ipi, 17);
    info.medium = ipi[21];
    info.product = text_field(ipi, 22, 20);
    info.scanner_vendor = text_field(ipi, 42, 20);
    info.scanner_product = text_field(ipi, 62, 16);
    info.workstation = text_field(ipi, 112, 20);
    const auto attr = pac.subspan(kAttributeBlock, 10);
    info.attributes = attr[2];
    info.rotation = static_cast<u8>(attr[2] & 0x03U);
    const u32 top = (attr[2] >> 2U) & 0x03U;
    info.top = top == 2 ? PcdLevel::sixteen_base : top == 1 ? PcdLevel::four_base : PcdLevel::base;
    info.ipe = (attr[2] & 0x10U) != 0;
    info.compression_class = static_cast<u8>((attr[2] >> 5U) & 0x03U);
    info.four_base_end = be16(attr, 3);
    info.sixteen_base_end = be16(attr, 5);
    info.interleave = attr[9];
    return info;
}

/// Reads the plain level, or rebuilds 4Base and 16Base from Base and the coded rows.
Result<PcdPlanes> decode_image_pac(std::span<const u8> pac, PcdLevel level) {
    auto info = read_image_pac_info(pac);
    if (!info.ok()) {
        return info.error();
    }
    if (info.value().interleave != 1) {
        return fail(ErrorCode::unsupported, "The Image Pac has ADPCM audio sectors");
    }
    if (pac.size() < kPcdBasePacBytes) {
        return fail(ErrorCode::parse, "The Image Pac is shorter than its Base levels");
    }
    switch (level) {
        case PcdLevel::base16: return read_plain(pac, kBase16Sector, 192, 128);
        case PcdLevel::base4: return read_plain(pac, kBase4Sector, 384, 256);
        case PcdLevel::base: return read_plain(pac, kBaseSector, 768, 512);
        case PcdLevel::four_base:
        case PcdLevel::sixteen_base: break;
    }
    if (static_cast<u8>(info.value().top) < static_cast<u8>(level)) {
        return fail(ErrorCode::unsupported, std::string("The Image Pac has no ") + to_string(level) + " level");
    }

    // 4Base: the interpolated Base luma and the luma rows. The chroma stays at the Base size.
    auto base = read_plain(pac, kBaseSector, 768, 512);
    PcdPlanes four;
    four.width = 1536;
    four.height = 1024;
    four.chroma_width = base.chroma_width;
    four.chroma_height = base.chroma_height;
    four.y = pcd_upsample(base.y, base.width, base.height);
    four.c1 = std::move(base.c1);
    four.c2 = std::move(base.c2);
    usize table_at = usize{kFourBaseTableSector} * kPcdSectorBytes;
    auto luma4 = read_table(pac, table_at);
    if (!luma4.ok()) {
        return luma4.error();
    }
    const u64 four_end = info.value().four_base_end > kFourBaseStreamSector
                             ? u64{info.value().four_base_end} * kPcdSectorBytes
                             : u64{pac.size()};
    std::array<CodedPlane, 4> planes4{};
    planes4[kPlaneLuma] = {&four.y, four.width, four.height, &luma4.value(), 1};
    const usize rows4 =
        add_rows(pac, u64{kFourBaseStreamSector} * kPcdSectorBytes * 8, four_end * 8, four.height, planes4);
    four.bad_rows = four.height - std::min<usize>(rows4, four.height);
    if (level == PcdLevel::four_base) {
        return four;
    }

    // 16Base: the interpolated 4Base luma and the twice interpolated Base chroma, and their rows.
    const u32 start = info.value().four_base_end;
    if (start <= kFourBaseStreamSector || u64{start + kSixteenBaseStreamOffset} * kPcdSectorBytes > pac.size()) {
        return fail(ErrorCode::parse, "The 16Base start sector of the Image Pac is not valid");
    }
    table_at = usize{start + kSixteenBaseTableOffset} * kPcdSectorBytes;
    auto luma16 = read_table(pac, table_at);
    if (!luma16.ok()) {
        return luma16.error();
    }
    auto c1_16 = read_table(pac, table_at);
    if (!c1_16.ok()) {
        return c1_16.error();
    }
    auto c2_16 = read_table(pac, table_at);
    if (!c2_16.ok()) {
        return c2_16.error();
    }
    PcdPlanes sixteen;
    sixteen.width = 3072;
    sixteen.height = 2048;
    sixteen.chroma_width = 1536;
    sixteen.chroma_height = 1024;
    sixteen.y = pcd_upsample(four.y, four.width, four.height);
    sixteen.c1 = pcd_upsample(pcd_upsample(four.c1, 384, 256), 768, 512);
    sixteen.c2 = pcd_upsample(pcd_upsample(four.c2, 384, 256), 768, 512);
    std::array<CodedPlane, 4> planes16{};
    planes16[kPlaneLuma] = {&sixteen.y, sixteen.width, sixteen.height, &luma16.value(), 1};
    planes16[kPlaneC1] = {&sixteen.c1, sixteen.chroma_width, sixteen.chroma_height, &c1_16.value(), 2};
    planes16[kPlaneC2] = {&sixteen.c2, sixteen.chroma_width, sixteen.chroma_height, &c2_16.value(), 2};
    const u64 sixteen_end =
        info.value().sixteen_base_end > start ? u64{info.value().sixteen_base_end} * kPcdSectorBytes : u64{pac.size()};
    const usize rows16 = add_rows(pac, u64{start + kSixteenBaseStreamOffset} * kPcdSectorBytes * 8, sixteen_end * 8,
                                  sixteen.height, planes16);
    const usize want = usize{sixteen.height} + 2 * usize{sixteen.chroma_height};
    sixteen.bad_rows = four.bad_rows + want - std::min(rows16, want);
    return sixteen;
}

/// Copies each sample to the even place, and puts the rounded mean of its neighbours between.
std::vector<u8> pcd_upsample(std::span<const u8> plane, u32 width, u32 height) {
    const usize ow = usize{width} * 2;
    std::vector<u8> out(ow * usize{height} * 2);
    for (u32 y = 0; y < height; ++y) {
        const u8* row = plane.data() + usize{y} * width;
        const u8* next = plane.data() + usize{std::min(y + 1, height - 1)} * width;
        u8* even = out.data() + usize{2 * y} * ow;
        u8* odd = even + ow;
        for (u32 x = 0; x < width; ++x) {
            const u32 x1 = std::min(x + 1, width - 1);
            const u32 a = row[x];
            const u32 b = row[x1];
            const u32 c = next[x];
            const u32 d = next[x1];
            even[2 * x] = static_cast<u8>(a);
            even[2 * x + 1] = static_cast<u8>((a + b + 1) >> 1U);
            odd[2 * x] = static_cast<u8>((a + c + 1) >> 1U);
            odd[2 * x + 1] = static_cast<u8>((a + b + c + d + 2) >> 2U);
        }
    }
    return out;
}

/// Brings the chroma to the luma size, then converts each pixel.
PcdRgb pcd_to_rgb(const PcdPlanes& planes, PcdColor color) {
    std::vector<u8> c1 = planes.c1;
    std::vector<u8> c2 = planes.c2;
    u32 cw = planes.chroma_width;
    u32 ch = planes.chroma_height;
    while (cw != 0 && ch != 0 && cw < planes.width && ch < planes.height) {
        c1 = pcd_upsample(c1, cw, ch);
        c2 = pcd_upsample(c2, cw, ch);
        cw *= 2;
        ch *= 2;
    }
    PcdRgb out;
    out.width = planes.width;
    out.height = planes.height;
    const usize pixels = usize{planes.width} * planes.height;
    out.rgb.resize(pixels * 3);
    if (cw != planes.width || ch != planes.height) {
        return out;  // The planes do not fit: give black.
    }
    for (usize i = 0; i < pixels; ++i) {
        const f64 y = planes.y[i];
        const f64 a = c1[i];
        const f64 b = c2[i];
        u8* o = out.rgb.data() + i * 3;
        if (color == PcdColor::kodak) {
            const f64 l = 1.3584 * y;
            const f64 c1n = 2.2179 * (a - 156.0);
            const f64 c2n = 1.8215 * (b - 137.0);
            o[0] = to_byte(l + c2n);
            o[1] = to_byte(l - 0.194 * c1n - 0.509 * c2n);
            o[2] = to_byte(l + c1n);
        } else {
            const f64 yp = y * 1.402 / 255.0;
            const f64 c1p = (a - 156.0) / 111.40;
            const f64 c2p = (b - 137.0) / 135.64;
            const f64 r = yp + c2p;
            const f64 bl = yp + c1p;
            const f64 g = (yp - 0.299 * r - 0.114 * bl) / 0.587;
            o[0] = srgb_byte(linear(r));
            o[1] = srgb_byte(linear(g));
            o[2] = srgb_byte(linear(bl));
        }
    }
    return out;
}

/// Moves each pixel to its place in the turned picture.
PcdRgb rotate_rgb(const PcdRgb& picture, u8 rotation) {
    rotation &= 0x03U;
    if (rotation == 0) {
        return picture;
    }
    const u32 w = picture.width;
    const u32 h = picture.height;
    PcdRgb out;
    out.width = rotation == 2 ? w : h;
    out.height = rotation == 2 ? h : w;
    out.rgb.resize(picture.rgb.size());
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u32 ox = 0;
            u32 oy = 0;
            if (rotation == 1) {
                ox = y;
                oy = w - 1 - x;
            } else if (rotation == 2) {
                ox = w - 1 - x;
                oy = h - 1 - y;
            } else {
                ox = h - 1 - y;
                oy = x;
            }
            std::memcpy(out.rgb.data() + (usize{oy} * out.width + ox) * 3, picture.rgb.data() + (usize{y} * w + x) * 3,
                        3);
        }
    }
    return out;
}

/// Checks the signature and the length, then reads the fields and the picture list.
Result<PcdDiscInfo> parse_info_pcd(std::span<const u8> bytes) {
    if (bytes.size() < 0x6A || std::memcmp(bytes.data(), "PHOTO_CD", 8) != 0) {
        return fail(ErrorCode::parse, "The file is not INFO.PCD (no PHOTO_CD)");
    }
    PcdDiscInfo info;
    info.version_major = bytes[8];
    info.version_minor = bytes[9];
    info.serial = text_field(bytes, 0x0A, 12);
    info.created = static_cast<s64>(be32(bytes, 0x16));
    info.modified = static_cast<s64>(be32(bytes, 0x1A));
    const usize count = be16(bytes, 0x1E);
    if (bytes.size() < 0x6A + 6 * count) {
        return fail(ErrorCode::parse, "INFO.PCD is shorter than its picture list");
    }
    for (usize i = 0; i < count; ++i) {
        info.images.push_back({be32(bytes, 0x6A + 6 * i), bytes[0x6E + 6 * i]});
    }
    return info;
}

/// Checks the signature and the length, then reads the rotation of each thumbnail.
Result<PcdOverview> parse_overview_pcd(std::span<const u8> bytes) {
    if (bytes.size() < 0x0C || std::memcmp(bytes.data(), "PCD_OPA", 7) != 0) {
        return fail(ErrorCode::parse, "The file is not OVERVIEW.PCD (no PCD_OPA)");
    }
    const usize count = be16(bytes, 0x0A);
    if (bytes.size() < (5 + 18 * count) * kPcdSectorBytes || bytes.size() < 0x0C + count) {
        return fail(ErrorCode::parse, "OVERVIEW.PCD is shorter than its thumbnails");
    }
    PcdOverview overview;
    for (usize i = 0; i < count; ++i) {
        overview.rotations.push_back(static_cast<u8>(bytes[0x0C + i] & 0x03U));
    }
    return overview;
}

/// Reads the 18 sectors of a thumbnail as a plain Base/16 level.
Result<PcdPlanes> overview_thumbnail(std::span<const u8> bytes, usize index) {
    auto overview = parse_overview_pcd(bytes);
    if (!overview.ok()) {
        return overview.error();
    }
    if (index >= overview.value().rotations.size()) {
        return fail(ErrorCode::invalid_argument, "OVERVIEW.PCD has no such thumbnail");
    }
    return read_plain(bytes, static_cast<u32>(5 + 18 * index), 192, 128);
}

/// Reads the raw sectors in parts and copies the user data of each.
Result<void> RawSectorSource::read(u64 first, u32 count, std::span<u8> out) {
    constexpr u32 kRaw = 2352;
    if (parent_.block_size() != kRaw) {
        return fail(ErrorCode::invalid_argument, "A raw sector source needs 2352-byte sectors");
    }
    if (out.size() < usize{count} * kPcdSectorBytes) {
        return fail(ErrorCode::invalid_argument, "The buffer is too small");
    }
    std::vector<u8> raw(usize{kRaw} * 16);
    for (u32 done = 0; done < count;) {
        const u32 n = std::min<u32>(16, count - done);
        if (auto r = parent_.read(first + done, n, std::span(raw).first(usize{n} * kRaw)); !r.ok()) {
            return r;
        }
        for (u32 i = 0; i < n; ++i) {
            const u8* sector = raw.data() + usize{i} * kRaw;
            const usize offset = sector[15] == 2 ? 24 : 16;
            std::memcpy(out.data() + usize{done + i} * kPcdSectorBytes, sector + offset, kPcdSectorBytes);
        }
        done += n;
    }
    return {};
}

/// Lists the root, PHOTO_CD and PHOTO_CD/IMAGES, and reads INFO.PCD.
Result<PhotoCd> find_photo_cd(IsoVolume& volume) {
    auto root = volume.list(volume.root());
    if (!root.ok()) {
        return root.error();
    }
    const Entry* folder = find_name(root.value(), "PHOTO_CD", true);
    if (folder == nullptr) {
        return fail(ErrorCode::not_found, "The volume has no PHOTO_CD folder");
    }
    auto photo = volume.list(*folder);
    if (!photo.ok()) {
        return photo.error();
    }
    const Entry* images = find_name(photo.value(), "IMAGES", true);
    if (images == nullptr) {
        return fail(ErrorCode::not_found, "The volume has no PHOTO_CD/IMAGES folder");
    }
    auto list = volume.list(*images);
    if (!list.ok()) {
        return list.error();
    }
    PhotoCd disc;
    for (const auto& e : list.value()) {
        if (!e.folder && e.name.size() > 4 && same_name(std::string_view(e.name).substr(e.name.size() - 4), ".PCD")) {
            disc.images.push_back(e);
        }
    }
    std::sort(disc.images.begin(), disc.images.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    if (const Entry* overview = find_name(photo.value(), "OVERVIEW.PCD", false); overview != nullptr) {
        disc.overview = *overview;
    }
    if (const Entry* info = find_name(photo.value(), "INFO.PCD", false); info != nullptr) {
        if (auto bytes = read_iso_file(volume, *info); bytes.ok()) {
            if (auto parsed = parse_info_pcd(bytes.value()); parsed.ok()) {
                disc.info = std::move(parsed).value();
            }
        }
    }
    return disc;
}

/// Reads the file from offset 0 to its size.
Result<std::vector<u8>> read_iso_file(IsoVolume& volume, const Entry& file) {
    std::vector<u8> bytes(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, bytes);
    if (!n.ok()) {
        return n.error();
    }
    bytes.resize(n.value());
    return bytes;
}

}  // namespace dc::fs

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The StuffIt reader, from the public format write-ups of the XADMaster project wiki ("StuffItFormat",
// "StuffIt5Format", "Rle90Algorithm", "CompressAlgorithm", "StuffItAlgorithm3", "StuffItAlgorithm13" and
// "StuffItArsenicAlgorithm", the last one by Matthew Russotto). No decoder source code was read. The section names in
// the comments are the names of those pages.

#include "archive_internal.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs::detail {

namespace {

/// The first magic numbers of the old format ("Archive header" of StuffItFormat).
constexpr std::array<std::string_view, 9> kClassicMagics{"SIT!", "ST46", "ST50", "ST60", "ST65",
                                                         "STin", "STi2", "STi3", "STi4"};
/// The second magic number of the old format, at byte 10.
constexpr std::string_view kClassicMagic2 = "rLau";
/// The bytes of the old archive header.
constexpr u64 kClassicHeader = 22;
/// The bytes of an old file header.
constexpr u64 kClassicEntry = 112;
/// The compression method of an old folder start and folder end.
constexpr u8 kFolderStart = 32;
/// The end of a folder.
constexpr u8 kFolderEnd = 33;
/// The start of the magic string of StuffIt 5 ("Archive header" of StuffIt5Format).
constexpr std::string_view kFiveMagic = "StuffIt (c)1997-";
/// The identifier of a StuffIt 5 entry.
constexpr u32 kFiveEntryId = 0xA5A5A5A5;
/// The most bits of an LZW code of method 2.
constexpr unsigned kLzwMaxBits = 14;

/// Gives a big-endian u16.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>(get_be(p, 2));
}
/// Gives a big-endian u32.
u32 be32(const u8* p) noexcept {
    return static_cast<u32>(get_be(p, 4));
}

/// A fork of a file in the archive: where its compressed bytes are and how to expand them.
struct Fork {
    u64 offset{0};      ///< The byte offset of the compressed bytes in the file.
    u64 packed{0};      ///< The compressed bytes.
    u64 size{0};        ///< The expanded bytes.
    u8 method{0};       ///< The compression method (0 to 15).
    u16 crc{0};         ///< The CRC-16 of the expanded bytes.
    bool check{false};  ///< The CRC-16 is there (StuffIt 5 has none for method 15).
};

/// Reads bits from a byte span, least significant bit first. A read past the end gives zero bits and sets overrun.
class LsbBits {
public:
    /// Reads from bytes.
    explicit LsbBits(std::span<const u8> bytes) : bytes_(bytes) {}
    /// Reads n bits (0 to 25).
    u32 read(unsigned n) {
        fill(n);
        const u32 v = static_cast<u32>(buffer_ & ((u64{1} << n) - 1));
        buffer_ >>= n;
        count_ -= n;
        return v;
    }
    /// Gives the next n bits (at most 25) without using them.
    u32 peek(unsigned n) {
        fill(n);
        return static_cast<u32>(buffer_ & ((u64{1} << n) - 1));
    }
    /// Uses n bits that peek() gave.
    void skip(unsigned n) {
        buffer_ >>= n;
        count_ -= n;
    }
    /// Tells if a read went more than 4 bytes past the end.
    [[nodiscard]] bool overrun() const noexcept { return extra_ > 4; }

private:
    /// Fills the buffer to at least n bits.
    void fill(unsigned n) {
        while (count_ < n) {
            u64 byte = 0;
            if (at_ < bytes_.size()) {
                byte = bytes_[at_++];
            } else {
                ++extra_;
            }
            buffer_ |= byte << count_;
            count_ += 8;
        }
    }

    std::span<const u8> bytes_;
    usize at_{0};
    u64 buffer_{0};
    unsigned count_{0};
    usize extra_{0};
};

/// Reads bits from a byte span, most significant bit first. A read past the end gives zero bits and sets overrun.
class MsbBits {
public:
    /// Reads from bytes.
    explicit MsbBits(std::span<const u8> bytes) : bytes_(bytes) {}
    /// Reads one bit.
    u32 bit() {
        if (count_ == 0) {
            if (at_ < bytes_.size()) {
                byte_ = bytes_[at_++];
            } else {
                byte_ = 0;
                ++extra_;
            }
            count_ = 8;
        }
        --count_;
        return (byte_ >> count_) & 1U;
    }
    /// Reads n bits, the first bit as the highest.
    u32 read(unsigned n) {
        u32 v = 0;
        for (unsigned i = 0; i < n; ++i) {
            v = (v << 1) | bit();
        }
        return v;
    }
    /// Tells if a read went more than 4 bytes past the end.
    [[nodiscard]] bool overrun() const noexcept { return extra_ > 4; }

private:
    std::span<const u8> bytes_;
    usize at_{0};
    u32 byte_{0};
    unsigned count_{0};
    usize extra_{0};
};

/// Gives the error of compressed data that is not valid.
Error bad_data(std::string_view what) {
    return Error{ErrorCode::parse, "The StuffIt data is damaged: " + std::string(what)};
}

// ---------------------------------------------------------------------------------------------------------------------
// Method 1: Rle90Algorithm.

/// Expands RLE90 data: 0x90 N repeats the last byte N - 1 more times, and 0x90 0 is the byte 0x90.
Result<std::vector<u8>> expand_rle90(std::span<const u8> in, u64 size) {
    std::vector<u8> out;
    out.reserve(static_cast<usize>(size));
    for (usize i = 0; i < in.size() && out.size() < size; ++i) {
        if (in[i] != 0x90) {
            out.push_back(in[i]);
            continue;
        }
        if (++i >= in.size()) {
            break;
        }
        if (in[i] == 0) {
            out.push_back(0x90);
        } else if (!out.empty()) {
            const u8 last = out.back();
            for (unsigned k = 1; k < in[i] && out.size() < size; ++k) {
                out.push_back(last);
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Method 2: CompressAlgorithm, 14 bits at most, block mode.

/// Expands LZW data of the compress program: codes of 9 to 14 bits, least significant bit first, with a clear code.
Result<std::vector<u8>> expand_lzw(std::span<const u8> in, u64 size) {
    std::vector<u8> out;
    out.reserve(static_cast<usize>(size));
    std::vector<u16> prefix(usize{1} << kLzwMaxBits);
    std::vector<u8> suffix(usize{1} << kLzwMaxBits);
    std::vector<u8> stack;
    LsbBits bits(in);
    unsigned width = 9;
    u32 next = 257;
    s32 previous = -1;
    u8 first = 0;
    u64 codes_at_width = 0;
    while (out.size() < size) {
        const u32 code = bits.read(width);
        if (bits.overrun()) {
            break;
        }
        ++codes_at_width;
        if (code == 256) {
            // The rest of the batch of 8 codes is discarded ("Bit stream synchronization").
            while (codes_at_width % 8 != 0) {
                (void)bits.read(width);
                ++codes_at_width;
            }
            width = 9;
            next = 257;
            previous = -1;
            codes_at_width = 0;
            continue;
        }
        if (previous < 0) {
            if (code > 255) {
                return bad_data("an LZW code is not a byte after a clear code");
            }
            first = static_cast<u8>(code);
            out.push_back(first);
            previous = static_cast<s32>(code);
            continue;
        }
        stack.clear();
        u32 c = code;
        if (code > next) {
            return bad_data("an LZW code is not in the table");
        }
        if (code == next) {
            stack.push_back(first);
            c = static_cast<u32>(previous);
        }
        while (c > 255) {
            stack.push_back(suffix[c]);
            c = prefix[c];
        }
        stack.push_back(static_cast<u8>(c));
        first = static_cast<u8>(c);
        for (auto it = stack.rbegin(); it != stack.rend() && out.size() < size; ++it) {
            out.push_back(*it);
        }
        if (next < (u32{1} << kLzwMaxBits)) {
            prefix[next] = static_cast<u16>(previous);
            suffix[next] = first;
            ++next;
        }
        previous = static_cast<s32>(code);
        if (next >= (u32{1} << width) && width < kLzwMaxBits) {
            ++width;
            codes_at_width = 0;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Method 3: StuffItAlgorithm3, Huffman codes of bytes.

/// Expands method 3 data: a Huffman tree (1 = leaf with 8 bits, 0 = branch), then codes, most significant bit first.
Result<std::vector<u8>> expand_huffman(std::span<const u8> in, u64 size) {
    struct Node {
        s32 child[2]{-1, -1};
        s32 value{-1};
    };
    std::vector<Node> nodes;
    MsbBits bits(in);
    // The tree is read without recursion: a stack of the nodes whose branches are still to read.
    std::vector<std::pair<s32, int>> todo;
    nodes.push_back({});
    todo.emplace_back(0, -1);
    while (!todo.empty()) {
        if (nodes.size() > 512 || bits.overrun()) {
            return bad_data("the Huffman tree of method 3 is not valid");
        }
        auto [node, side] = todo.back();
        todo.pop_back();
        s32 target = node;
        if (side >= 0) {
            target = static_cast<s32>(nodes.size());
            nodes.push_back({});
            nodes[static_cast<usize>(node)].child[side] = target;
        }
        if (bits.bit() == 1) {
            nodes[static_cast<usize>(target)].value = static_cast<s32>(bits.read(8));
        } else {
            todo.emplace_back(target, 1);
            todo.emplace_back(target, 0);
        }
    }
    std::vector<u8> out;
    out.reserve(static_cast<usize>(size));
    while (out.size() < size) {
        s32 at = 0;
        while (nodes[static_cast<usize>(at)].value < 0) {
            at = nodes[static_cast<usize>(at)].child[bits.bit()];
            if (at < 0 || bits.overrun()) {
                return bad_data("a Huffman code of method 3 is not valid");
            }
        }
        out.push_back(static_cast<u8>(nodes[static_cast<usize>(at)].value));
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Method 13: StuffItAlgorithm13, LZSS and Huffman.

/// A prefix code that is read least significant bit first: a table for short codes and a tree for long codes.
class PrefixCode {
public:
    /// The bits of the table.
    static constexpr unsigned kTableBits = 10;

    /// Builds the code from code lengths ("Building the codes"): ascending length and value, codes of 32 bits whose
    /// first bit read is the highest bit.
    static Result<PrefixCode> from_lengths(std::span<const int> lengths) {
        PrefixCode out;
        u64 code = 0;
        for (int length = 1; length <= 32; ++length) {
            for (usize i = 0; i < lengths.size(); ++i) {
                if (lengths[i] != length) {
                    continue;
                }
                if (code >= (u64{1} << 32)) {
                    return bad_data("a prefix code of method 13 has too many codes");
                }
                std::vector<u8> path(static_cast<usize>(length));
                for (int b = 0; b < length; ++b) {
                    path[static_cast<usize>(b)] = static_cast<u8>((code >> (31 - b)) & 1U);
                }
                if (auto ok = out.add(path, static_cast<s32>(i)); !ok) {
                    return ok.error();
                }
                code += u64{1} << (32 - length);
            }
        }
        out.make_table();
        return out;
    }

    /// Builds a code from bit strings that are given in the order of reading (bit 0 first).
    static Result<PrefixCode> from_codes(std::span<const int> codes, std::span<const int> lengths) {
        PrefixCode out;
        for (usize i = 0; i < codes.size(); ++i) {
            std::vector<u8> path(static_cast<usize>(lengths[i]));
            for (int b = 0; b < lengths[i]; ++b) {
                path[static_cast<usize>(b)] = static_cast<u8>((static_cast<unsigned>(codes[i]) >> b) & 1U);
            }
            if (auto ok = out.add(path, static_cast<s32>(i)); !ok) {
                return ok.error();
            }
        }
        out.make_table();
        return out;
    }

    /// Reads one value.
    Result<u32> read(LsbBits& bits) const {
        const Slot& slot = table_[bits.peek(kTableBits)];
        if (slot.length > 0) {
            bits.skip(slot.length);
            return static_cast<u32>(slot.value);
        }
        if (slot.node < 0) {
            return bad_data("a prefix code of method 13 is not valid");
        }
        bits.skip(kTableBits);
        s32 at = slot.node;
        for (unsigned depth = kTableBits; nodes_[static_cast<usize>(at)].value < 0; ++depth) {
            if (depth > 32 || bits.overrun()) {
                return bad_data("a prefix code of method 13 is not valid");
            }
            at = nodes_[static_cast<usize>(at)].child[bits.read(1)];
            if (at < 0) {
                return bad_data("a prefix code of method 13 is not valid");
            }
        }
        return static_cast<u32>(nodes_[static_cast<usize>(at)].value);
    }

private:
    /// A node of the tree.
    struct Node {
        s32 child[2]{-1, -1};
        s32 value{-1};
    };
    /// An entry of the table: a value with its length, or the tree node after kTableBits bits.
    struct Slot {
        unsigned length{0};
        s32 value{-1};
        s32 node{-1};
    };

    /// Makes an empty code with a root node.
    PrefixCode() : nodes_(1) {}

    /// Adds a code. A code that is the prefix of another one gives parse.
    Result<void> add(const std::vector<u8>& path, s32 value) {
        s32 at = 0;
        for (const u8 b : path) {
            if (nodes_[static_cast<usize>(at)].value >= 0) {
                return bad_data("a prefix code of method 13 has a code inside another");
            }
            s32 next = nodes_[static_cast<usize>(at)].child[b];
            if (next < 0) {
                next = static_cast<s32>(nodes_.size());
                nodes_.push_back({});
                nodes_[static_cast<usize>(at)].child[b] = next;
            }
            at = next;
        }
        if (nodes_[static_cast<usize>(at)].value >= 0 || nodes_[static_cast<usize>(at)].child[0] >= 0 ||
            nodes_[static_cast<usize>(at)].child[1] >= 0) {
            return bad_data("a prefix code of method 13 has a code inside another");
        }
        nodes_[static_cast<usize>(at)].value = value;
        return {};
    }

    /// Fills the table: for each kTableBits-bit value, walks the tree.
    void make_table() {
        table_.assign(usize{1} << kTableBits, Slot{});
        for (u32 index = 0; index < table_.size(); ++index) {
            s32 at = 0;
            unsigned depth = 0;
            while (at >= 0 && nodes_[static_cast<usize>(at)].value < 0 && depth < kTableBits) {
                at = nodes_[static_cast<usize>(at)].child[(index >> depth) & 1U];
                ++depth;
            }
            Slot& slot = table_[index];
            if (at >= 0 && nodes_[static_cast<usize>(at)].value >= 0) {
                slot.length = depth;
                slot.value = nodes_[static_cast<usize>(at)].value;
            } else {
                slot.node = at;
            }
        }
    }

    std::vector<Node> nodes_;
    std::vector<Slot> table_;
};

/// The meta-code of method 13 ("Meta-code bit sequences and lengths").
constexpr std::array<int, 37> kMetaCodes{0x5d8, 0x058, 0x040, 0x0c0, 0x000, 0x078, 0x02b, 0x014, 0x00c, 0x01c,
                                         0x01b, 0x00b, 0x010, 0x020, 0x038, 0x018, 0x0d8, 0xbd8, 0x180, 0x680,
                                         0x380, 0xf80, 0x780, 0x480, 0x080, 0x280, 0x3d8, 0xfd8, 0x7d8, 0x9d8,
                                         0x1d8, 0x004, 0x001, 0x002, 0x007, 0x003, 0x008};
/// The lengths of the meta-code.
constexpr std::array<int, 37> kMetaLengths{11, 8,  8,  8,  8,  7,  6,  5,  5,  5,  5,  6,  5, 6, 7, 7, 9, 12, 10,
                                           11, 11, 12, 12, 11, 11, 11, 12, 12, 12, 12, 12, 5, 2, 2, 3, 4, 5};

#include "stuffit_tables.inc"

/// Reads the code lengths of one code with the meta-code ("Reading a code").
Result<std::vector<int>> read_lengths(LsbBits& bits, const PrefixCode& meta, usize count) {
    std::vector<int> lengths(count, 0);
    int length = 0;
    usize i = 0;
    /// Sets the next n code lengths to the length variable.
    const auto repeat = [&](u32 n) -> bool {
        for (u32 k = 0; k < n; ++k) {
            if (i >= count) {
                return false;
            }
            lengths[i++] = std::max(length, 0);
        }
        return true;
    };
    while (i < count) {
        auto v = meta.read(bits);
        if (!v) {
            return v.error();
        }
        const u32 value = v.value();
        bool ok = true;
        if (value < 31) {
            length = static_cast<int>(value) + 1;
        } else if (value == 31) {
            length = -1;
        } else if (value == 32) {
            ++length;
        } else if (value == 33) {
            --length;
        } else if (value == 34) {
            ok = repeat(bits.read(1));
        } else if (value == 35) {
            ok = repeat(bits.read(3) + 2);
        } else {
            ok = repeat(bits.read(6) + 10);
        }
        if (!ok || length > 32 || length < -1 || bits.overrun()) {
            return bad_data("the code lengths of method 13 are not valid");
        }
        if (i < count) {
            lengths[i++] = std::max(length, 0);
        }
    }
    return lengths;
}

/// Expands method 13 data.
Result<std::vector<u8>> expand_method13(std::span<const u8> in, u64 size) {
    if (in.empty()) {
        return bad_data("method 13 data is empty");
    }
    LsbBits bits(in.subspan(1));
    const u8 header = in[0];
    const unsigned set = header >> 4;
    std::vector<PrefixCode> codes;
    if (set == 0) {
        auto meta = PrefixCode::from_codes(kMetaCodes, kMetaLengths);
        if (!meta) {
            return meta.error();
        }
        auto first = read_lengths(bits, meta.value(), 321);
        if (!first) {
            return first.error();
        }
        std::vector<int> second_lengths = first.value();
        if ((header & 0x08) == 0) {
            auto second = read_lengths(bits, meta.value(), 321);
            if (!second) {
                return second.error();
            }
            second_lengths = std::move(second.value());
        }
        auto offsets = read_lengths(bits, meta.value(), (header & 0x07U) + 10U);
        if (!offsets) {
            return offsets.error();
        }
        for (const auto* l : {&first.value(), &second_lengths, &offsets.value()}) {
            auto code = PrefixCode::from_lengths(*l);
            if (!code) {
                return code.error();
            }
            codes.push_back(std::move(code.value()));
        }
    } else if (set <= 5) {
        const auto& t = kPredefined13[set - 1];
        for (const auto l : {t.first, t.second, t.offsets}) {
            auto code = PrefixCode::from_lengths(l);
            if (!code) {
                return code.error();
            }
            codes.push_back(std::move(code.value()));
        }
    } else {
        return bad_data("method 13 names a code set that does not exist");
    }

    std::vector<u8> out;
    out.reserve(static_cast<usize>(size));
    const PrefixCode* literal = &codes[0];
    while (out.size() < size) {
        auto v = literal->read(bits);
        if (!v) {
            return v.error();
        }
        const u32 value = v.value();
        if (value < 256) {
            out.push_back(static_cast<u8>(value));
            literal = &codes[0];
            continue;
        }
        if (value == 320) {
            break;
        }
        u64 length = 0;
        if (value <= 317) {
            length = value - 253U;
        } else if (value == 318) {
            length = bits.read(10) + 65U;
        } else {
            length = bits.read(15) + 65U;
        }
        auto n = codes[2].read(bits);
        if (!n) {
            return n.error();
        }
        u64 offset = 0;
        if (n.value() > 0) {
            if (n.value() > 25) {
                return bad_data("an offset of method 13 is too long");
            }
            offset = (u64{1} << (n.value() - 1)) | bits.read(n.value() - 1);
        }
        if (offset + 1 > out.size() || bits.overrun()) {
            return bad_data("a match of method 13 starts before the data");
        }
        usize from = out.size() - 1 - static_cast<usize>(offset);
        for (u64 k = 0; k < length && out.size() < size; ++k) {
            out.push_back(out[from++]);
        }
        literal = &codes[1];
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Method 15: StuffItArsenicAlgorithm.

/// An adaptive model of the Arsenic coder ("The Models").
class ArsenicModel {
public:
    /// Makes a model of the symbols first to first + count - 1.
    ArsenicModel(u32 first, u32 count, u32 increment, u32 limit)
        : first_(first), increment_(increment), limit_(limit), frequencies_(count, increment) {
        total_ = count * increment;
    }
    /// The first symbol.
    [[nodiscard]] u32 first() const noexcept { return first_; }
    /// The total of the frequencies.
    [[nodiscard]] u32 total() const noexcept { return total_; }
    /// Finds the symbol of a frequency and gives its index, low and high.
    void find(u32 frequency, u32& index, u32& low, u32& high) const {
        u32 sum = 0;
        for (u32 i = 0; i < frequencies_.size(); ++i) {
            if (frequency < sum + frequencies_[i] || i + 1 == frequencies_.size()) {
                index = i;
                low = sum;
                high = sum + frequencies_[i];
                return;
            }
            sum += frequencies_[i];
        }
    }
    /// Counts a symbol, and halves the frequencies when the total is over the limit.
    void update(u32 index) {
        frequencies_[index] += increment_;
        total_ += increment_;
        if (total_ > limit_) {
            total_ = 0;
            for (auto& f : frequencies_) {
                f = (f + 1) / 2;
                total_ += f;
            }
        }
    }

private:
    u32 first_;
    u32 increment_;
    u32 limit_;
    std::vector<u32> frequencies_;
    u32 total_{0};
};

/// The arithmetic decoder of Arsenic ("Decoder pseudocode"), 26 bits.
class ArsenicCoder {
public:
    /// Starts the decoder: reads 26 bits.
    explicit ArsenicCoder(std::span<const u8> in) : bits_(in) {
        for (int i = 0; i < kBits; ++i) {
            code_ = (code_ << 1) | bits_.bit();
        }
    }
    /// Decodes one symbol with a model and counts it.
    Result<u32> decode(ArsenicModel& model) {
        const u32 total = model.total();
        const u32 step = range_ / total;
        if (step == 0) {
            return bad_data("the Arsenic coder lost its range");
        }
        const u32 frequency = std::min(code_ / step, total - 1);
        u32 index = 0;
        u32 low = 0;
        u32 high = 0;
        model.find(frequency, index, low, high);
        const u32 low_increment = step * low;
        code_ -= low_increment;
        if (high == total) {
            range_ -= low_increment;
        } else {
            range_ = (high - low) * step;
        }
        while (range_ <= kHalf) {
            range_ <<= 1;
            code_ = (code_ << 1) | bits_.bit();
        }
        model.update(index);
        if (bits_.overrun()) {
            return bad_data("the Arsenic data is cut off");
        }
        return model.first() + index;
    }
    /// Decodes n bits with a model, least significant bit first.
    Result<u32> bits(ArsenicModel& model, unsigned n) {
        u32 v = 0;
        for (unsigned i = 0; i < n; ++i) {
            auto b = decode(model);
            if (!b) {
                return b.error();
            }
            v |= b.value() << i;
        }
        return v;
    }

private:
    static constexpr int kBits = 26;
    static constexpr u32 kOne = u32{1} << (kBits - 1);
    static constexpr u32 kHalf = u32{1} << (kBits - 2);

    MsbBits bits_;
    u32 range_{kOne};
    u32 code_{0};
};

/// The randomization table of Arsenic ("Appendix A").
constexpr std::array<u16, 256> kArsenicRandom{
    0xee, 0x56, 0xf8,  0xc3, 0x9d, 0x9f,  0xae, 0x2c, 0xad, 0xcd,  0x24, 0x9d, 0xa6, 0x101, 0x18, 0xb9, 0xa1, 0x82,
    0x75, 0xe9, 0x9f,  0x55, 0x66, 0x6a,  0x86, 0x71, 0xdc, 0x84,  0x56, 0x96, 0x56, 0xa1,  0x84, 0x78, 0xb7, 0x32,
    0x6a, 0x3,  0xe3,  0x2,  0x11, 0x101, 0x8,  0x44, 0x83, 0x100, 0x43, 0xe3, 0x1c, 0xf0,  0x86, 0x6a, 0x6b, 0xf,
    0x3,  0x2d, 0x86,  0x17, 0x7b, 0x10,  0xf6, 0x80, 0x78, 0x7a,  0xa1, 0xe1, 0xef, 0x8c,  0xf6, 0x87, 0x4b, 0xa7,
    0xe2, 0x77, 0xfa,  0xb8, 0x81, 0xee,  0x77, 0xc0, 0x9d, 0x29,  0x20, 0x27, 0x71, 0x12,  0xe0, 0x6b, 0xd1, 0x7c,
    0xa,  0x89, 0x7d,  0x87, 0xc4, 0x101, 0xc1, 0x31, 0xaf, 0x38,  0x3,  0x68, 0x1b, 0x76,  0x79, 0x3f, 0xdb, 0xc7,
    0x1b, 0x36, 0x7b,  0xe2, 0x63, 0x81,  0xee, 0xc,  0x63, 0x8b,  0x78, 0x38, 0x97, 0x9b,  0xd7, 0x8f, 0xdd, 0xf2,
    0xa3, 0x77, 0x8c,  0xc3, 0x39, 0x20,  0xb3, 0x12, 0x11, 0xe,   0x17, 0x42, 0x80, 0x2c,  0xc4, 0x92, 0x59, 0xc8,
    0xdb, 0x40, 0x76,  0x64, 0xb4, 0x55,  0x1a, 0x9e, 0xfe, 0x5f,  0x6,  0x3c, 0x41, 0xef,  0xd4, 0xaa, 0x98, 0x29,
    0xcd, 0x1f, 0x2,   0xa8, 0x87, 0xd2,  0xa0, 0x93, 0x98, 0xef,  0xc,  0x43, 0xed, 0x9d,  0xc2, 0xeb, 0x81, 0xe9,
    0x64, 0x23, 0x68,  0x1e, 0x25, 0x57,  0xde, 0x9a, 0xcf, 0x7f,  0xe5, 0xba, 0x41, 0xea,  0xea, 0x36, 0x1a, 0x28,
    0x79, 0x20, 0x5e,  0x18, 0x4e, 0x7c,  0x8e, 0x58, 0x7a, 0xef,  0x91, 0x2,  0x93, 0xbb,  0x56, 0xa1, 0x49, 0x1b,
    0x79, 0x92, 0xf3,  0x58, 0x4f, 0x52,  0x9c, 0x2,  0x77, 0xaf,  0x2a, 0x8f, 0x49, 0xd0,  0x99, 0x4d, 0x98, 0x101,
    0x60, 0x93, 0x100, 0x75, 0x31, 0xce,  0x49, 0x20, 0x56, 0x57,  0xe2, 0xf5, 0x26, 0x2b,  0x8a, 0xbf, 0xde, 0xd0,
    0x83, 0x34, 0xf4,  0x17};

/// Tells if bytes are UTF-8 with at least one character outside ASCII.
bool utf8_text(std::span<const u8> bytes) noexcept {
    bool wide = false;
    for (usize i = 0; i < bytes.size();) {
        const u8 b = bytes[i];
        usize n = 0;
        if (b < 0x80) {
            ++i;
            continue;
        }
        if (b >= 0xC2 && b <= 0xDF) {
            n = 1;
        } else if (b >= 0xE0 && b <= 0xEF) {
            n = 2;
        } else if (b >= 0xF0 && b <= 0xF4) {
            n = 3;
        } else {
            return false;
        }
        if (i + n >= bytes.size()) {
            return false;
        }
        for (usize k = 1; k <= n; ++k) {
            if ((bytes[i + k] & 0xC0) != 0x80) {
                return false;
            }
        }
        wide = true;
        i += n + 1;
    }
    return wide;
}

/// Gives the name of a StuffIt 5 entry. StuffIt on Mac OS X writes UTF-8 names; the older versions write Mac Roman.
/// A name that is valid UTF-8 with a character outside ASCII is read as UTF-8, because Mac Roman text is almost never
/// valid UTF-8.
std::string five_name(std::span<const u8> bytes) {
    if (!utf8_text(bytes)) {
        return mac_name(bytes);
    }
    std::string out(bytes.begin(), bytes.end());
    std::replace(out.begin(), out.end(), '/', ':');
    return out;
}

/// Gives the CRC-16 that StuffIt uses: polynomial 0x8005 with the low bit first (0xA001), start 0, no final XOR (the
/// "ARC" CRC-16). The write-ups give polynomial 0x1021, but the CRC values of real archives agree only with this one.
u16 crc16_arc(std::span<const u8> bytes) noexcept {
    static const std::array<u16, 256> kTable = [] {
        std::array<u16, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) != 0 ? (c >> 1) ^ 0xA001 : c >> 1;
            }
            t[i] = static_cast<u16>(c);
        }
        return t;
    }();
    u16 crc = 0;
    for (const u8 b : bytes) {
        crc = static_cast<u16>((crc >> 8) ^ kTable[(crc ^ b) & 0xFF]);
    }
    return crc;
}

/// Gives the CRC-32 (PKZIP) of bytes.
u32 crc32_of(std::span<const u8> bytes) {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1) : c >> 1;
            }
            t[i] = c;
        }
        return t;
    }();
    u32 crc = 0xFFFFFFFFU;
    for (const u8 b : bytes) {
        crc = table[(crc ^ b) & 0xFFU] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

/// Expands Arsenic data: blocks of an adaptive arithmetic coder, MTF with zero runs, an inverse BWT, the
/// randomization and a final RLE over the whole file. The CRC-32 at the end must match.
Result<std::vector<u8>> expand_arsenic(std::span<const u8> in, u64 size, u64 max_bytes) {
    ArsenicCoder coder(in);
    ArsenicModel initial(0, 2, 1, 256);
    auto a = coder.bits(initial, 8);
    auto s = a ? coder.bits(initial, 8) : a;
    if (!s || a.value() != 0x41 || s.value() != 0x73) {
        return bad_data("the Arsenic data does not start with \"As\"");
    }
    auto code = coder.bits(initial, 4);
    if (!code) {
        return code.error();
    }
    const unsigned block_bits = code.value() + 9;
    if (block_bits > 24) {
        return bad_data("the Arsenic block size is not valid");
    }
    const usize block_size = usize{1} << block_bits;
    std::vector<u8> out;
    out.reserve(static_cast<usize>(size));
    std::vector<u8> block;
    std::vector<u32> next;
    // The final RLE runs over the whole file: a run of 4 equal bytes is followed by a count.
    int run = 0;
    s32 last = -1;
    bool count_next = false;
    /// Gives one byte to the final RLE.
    const auto emit = [&](u8 b) {
        if (count_next) {
            out.insert(out.end(), b, static_cast<u8>(last));
            count_next = false;
            run = 0;
            return;
        }
        if (static_cast<s32>(b) == last) {
            ++run;
        } else {
            last = b;
            run = 1;
        }
        out.push_back(b);
        if (run == 4) {
            count_next = true;
        }
    };
    for (;;) {
        auto end = coder.bits(initial, 1);
        if (!end) {
            return end.error();
        }
        if (end.value() == 1) {
            break;
        }
        auto randomized = coder.bits(initial, 1);
        auto index = randomized ? coder.bits(initial, block_bits) : randomized;
        if (!index) {
            return index.error();
        }
        ArsenicModel selector(0, 11, 8, 1024);
        std::array<ArsenicModel, 7> models{ArsenicModel(2, 2, 8, 1024),    ArsenicModel(4, 4, 4, 1024),
                                           ArsenicModel(8, 8, 4, 1024),    ArsenicModel(16, 16, 4, 1024),
                                           ArsenicModel(32, 32, 2, 1024),  ArsenicModel(64, 64, 2, 1024),
                                           ArsenicModel(128, 128, 1, 1024)};
        std::array<u8, 256> mtf{};
        for (usize i = 0; i < 256; ++i) {
            mtf[i] = static_cast<u8>(i);
        }
        block.clear();
        u64 zero_count = 0;
        u64 zero_state = 0;
        /// Gives one value to the move-to-front decoder.
        const auto put = [&](u32 v) -> bool {
            if (block.size() >= block_size) {
                return false;
            }
            const u8 b = mtf[v];
            std::memmove(&mtf[1], &mtf[0], v);
            mtf[0] = b;
            block.push_back(b);
            return true;
        };
        for (;;) {
            auto sel = coder.decode(selector);
            if (!sel) {
                return sel.error();
            }
            const u32 v = sel.value();
            if (v <= 1) {
                if (zero_state == 0) {
                    zero_state = 1;
                    zero_count = v == 0 ? 1 : 2;
                } else {
                    zero_state *= 2;
                    zero_count += v == 0 ? zero_state : 2 * zero_state;
                }
                if (zero_count > block_size) {
                    return bad_data("an Arsenic block is larger than its size");
                }
                continue;
            }
            if (zero_state != 0) {
                if (block.size() + zero_count > block_size) {
                    return bad_data("an Arsenic block is larger than its size");
                }
                block.insert(block.end(), static_cast<usize>(zero_count), mtf[0]);
                zero_state = 0;
                zero_count = 0;
            }
            if (v == 10) {
                break;
            }
            u32 value = 1;
            if (v >= 3) {
                auto m = coder.decode(models[v - 3]);
                if (!m) {
                    return m.error();
                }
                value = m.value();
            }
            if (!put(value)) {
                return bad_data("an Arsenic block is larger than its size");
            }
        }
        if (block.empty()) {
            continue;
        }
        if (index.value() >= block.size()) {
            return bad_data("the Arsenic block index is outside the block");
        }
        // The inverse BWT ("Transforming").
        std::array<u32, 256> start{};
        for (const u8 b : block) {
            ++start[b];
        }
        u32 sum = 0;
        for (auto& c : start) {
            const u32 n = c;
            c = sum;
            sum += n;
        }
        next.assign(block.size(), 0);
        for (u32 i = 0; i < block.size(); ++i) {
            next[start[block[i]]++] = i;
        }
        u32 at = next[index.value()];
        usize random_index = 0;
        usize random_left = kArsenicRandom[0];
        for (usize k = 0; k < block.size(); ++k) {
            u8 b = block[at];
            at = next[at];
            if (randomized.value() == 1) {
                if (random_left == 0) {
                    b ^= 1;
                    random_index = (random_index + 1) % kArsenicRandom.size();
                    random_left = kArsenicRandom[random_index];
                }
                --random_left;
            }
            emit(b);
            if (out.size() > max_bytes) {
                return Error{ErrorCode::unsupported, "The StuffIt file is larger than the memory limit"};
            }
        }
    }
    auto crc = coder.bits(initial, 32);
    if (!crc) {
        return crc.error();
    }
    if (out.size() > size) {
        out.resize(static_cast<usize>(size));
    }
    if (crc.value() != crc32_of(out)) {
        return bad_data("the CRC-32 of method 15 does not match");
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// The archive.

/// A StuffIt archive: the forks of each entry, and the last expanded fork.
class StuffItArchive final : public Archive {
public:
    /// Reads the entries of an old archive or of a StuffIt 5 archive.
    static Result<std::unique_ptr<Archive>> open(std::unique_ptr<RandomFile> file, u64 offset, u64 size,
                                                 const ArchiveOptions& options) {
        return finish_open(std::unique_ptr<StuffItArchive>(new StuffItArchive(std::move(file), offset, size, options)));
    }

    /// Reads the entries of an archive whose source is set.
    static Result<std::unique_ptr<Archive>> finish_open(std::unique_ptr<StuffItArchive> out) {
        std::array<u8, 100> head{};
        if (out->size_ < kClassicHeader) {
            return fail(ErrorCode::parse, "The file is too small for a StuffIt archive");
        }
        if (auto ok = out->read_padded_at(out->base_, head); !ok) {
            return ok.error();
        }
        Result<void> ok = std::memcmp(head.data(), kFiveMagic.data(), kFiveMagic.size()) == 0 ? out->load_five(head)
                                                                                              : out->load_classic(head);
        if (!ok) {
            return ok.error();
        }
        const auto moved = out->finish_entries();
        std::vector<std::array<Fork, 2>> forks(out->entries_.size());
        for (usize i = 0; i < moved.size(); ++i) {
            if (moved[i] < forks.size()) {
                forks[moved[i]] = out->forks_[i];
            }
        }
        out->forks_ = std::move(forks);
        return std::unique_ptr<Archive>(std::move(out));
    }

    /// Reads a fork: method 0 from the file, the other methods from the expanded fork, which is kept.
    Result<usize> read(usize index, u64 offset, std::span<u8> out, ArchiveFork fork) override {
        if (index >= entries_.size() || entries_[index].folder) {
            return fail(ErrorCode::invalid_argument, "The entry is not a file of the StuffIt archive");
        }
        const Fork& f = forks_[index][fork == ArchiveFork::data ? 0 : 1];
        if (offset >= f.size || out.empty()) {
            return usize{0};
        }
        if (entries_[index].encrypted) {
            return fail(ErrorCode::unsupported, "The StuffIt file is encrypted, which this reader cannot read");
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), f.size - offset));
        if (f.method == 0) {
            if (offset + n > f.packed) {
                return fail(ErrorCode::parse, "A stored StuffIt fork is shorter than its size");
            }
            if (!checked_.contains(f.offset) && f.check) {
                auto all = load(f);
                if (!all) {
                    return all.error();
                }
            }
            if (auto ok = read_at(f.offset + offset, out.first(n)); !ok) {
                return ok.error();
            }
            return n;
        }
        if (cached_offset_ != f.offset || cached_.size() != f.size) {
            auto all = load(f);
            if (!all) {
                return all.error();
            }
            cached_ = std::move(all.value());
            cached_offset_ = f.offset;
        }
        std::copy_n(cached_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        return n;
    }

    /// Reads the entries of an archive that is in memory (the data fork of a BinHex file).
    static Result<std::unique_ptr<Archive>> open(std::vector<u8> bytes, const ArchiveOptions& options) {
        const u64 size = bytes.size();
        auto out = std::unique_ptr<StuffItArchive>(new StuffItArchive(nullptr, 0, size, options));
        out->memory_ = std::move(bytes);
        return finish_open(std::move(out));
    }

private:
    /// Keeps the file and the place of the archive in it.
    StuffItArchive(std::unique_ptr<RandomFile> file, u64 offset, u64 size, const ArchiveOptions& options)
        : file_(std::move(file)), base_(offset), size_(size), options_(options) {}

    /// Reads all of out from a byte offset of the file, or of the memory when there is no file.
    Result<void> read_at(u64 offset, std::span<u8> out) {
        if (file_) {
            return file_->read(offset, out);
        }
        if (offset > memory_.size() || out.size() > memory_.size() - offset) {
            return fail(ErrorCode::io, "A read is past the end of the StuffIt archive");
        }
        std::copy_n(memory_.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
        return {};
    }

    /// Reads out from a byte offset, and fills the part after the end with zeros.
    Result<void> read_padded_at(u64 offset, std::span<u8> out) {
        if (file_) {
            return file_->read_padded(offset, out);
        }
        std::fill(out.begin(), out.end(), u8{0});
        if (offset < memory_.size()) {
            const usize n = static_cast<usize>(std::min<u64>(out.size(), memory_.size() - offset));
            std::copy_n(memory_.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        }
        return {};
    }

    /// Expands a fork and checks its CRC-16.
    Result<std::vector<u8>> load(const Fork& f) {
        if (f.size > options_.max_memory_bytes || f.packed > options_.max_memory_bytes) {
            return fail(ErrorCode::unsupported, "The StuffIt fork is larger than the memory limit");
        }
        std::vector<u8> packed(static_cast<usize>(f.packed));
        if (auto ok = read_at(f.offset, packed); !ok) {
            return ok.error();
        }
        Result<std::vector<u8>> out = std::vector<u8>{};
        switch (f.method) {
            case 0: out = std::move(packed); break;
            case 1: out = expand_rle90(packed, f.size); break;
            case 2: out = expand_lzw(packed, f.size); break;
            case 3: out = expand_huffman(packed, f.size); break;
            case 13: out = expand_method13(packed, f.size); break;
            case 15: out = expand_arsenic(packed, f.size, options_.max_memory_bytes); break;
            default:
                return fail(ErrorCode::unsupported, "The StuffIt file uses compression method " +
                                                        std::to_string(f.method) + ", which this reader cannot read");
        }
        if (!out) {
            return out.error();
        }
        if (out.value().size() < f.size) {
            return fail(ErrorCode::parse, "A StuffIt fork expands to fewer bytes than its size");
        }
        out.value().resize(static_cast<usize>(f.size));
        if (f.check && crc16_arc(out.value()) != f.crc) {
            return fail(ErrorCode::parse, "A StuffIt fork has a wrong CRC-16");
        }
        if (f.method == 0) {
            checked_.insert(f.offset);
        }
        return out;
    }

    /// Adds an entry with its forks.
    Result<void> add(ArchiveEntry entry, const Fork& data, const Fork& resource) {
        if (entries_.size() >= options_.max_entries) {
            return fail(ErrorCode::parse, "The StuffIt archive has too many entries");
        }
        for (const Fork* f : {&data, &resource}) {
            if (f->packed > size_ || f->offset < base_ || f->offset - base_ > size_ - f->packed) {
                return fail(ErrorCode::parse, "A StuffIt fork is outside the archive");
            }
        }
        entries_.push_back(std::move(entry));
        forks_.push_back({data, resource});
        return {};
    }

    /// Reads the entries of the old format ("File headers" of StuffItFormat). Folders are a start entry and an end
    /// entry around their files.
    Result<void> load_classic(std::span<const u8> head) {
        const std::string_view magic(reinterpret_cast<const char*>(head.data()), 4);
        if (std::find(kClassicMagics.begin(), kClassicMagics.end(), magic) == kClassicMagics.end() ||
            std::memcmp(head.data() + 10, kClassicMagic2.data(), 4) != 0) {
            return fail(ErrorCode::parse, "The file is not a StuffIt archive");
        }
        info_.format = ArchiveFormat::stuffit;
        const u64 end = std::min<u64>(size_, std::max<u64>(be32(head.data() + 6), kClassicHeader));
        std::vector<std::string> folders;
        std::array<u8, kClassicEntry> h{};
        for (u64 at = kClassicHeader; at + kClassicEntry <= end;) {
            if (auto ok = read_at(base_ + at, h); !ok) {
                return ok.error();
            }
            if (crc16_arc(std::span<const u8>(h).first(110)) != be16(&h[110])) {
                return fail(ErrorCode::parse, "A StuffIt file header has a wrong CRC-16");
            }
            at += kClassicEntry;
            const std::string name = mac_name(std::span<const u8>(&h[3], std::min<usize>(h[2], 63)));
            const std::string path = folders.empty() ? name : folders.back() + "/" + name;
            if (h[0] == kFolderStart || h[1] == kFolderStart) {
                if (folders.size() > 256) {
                    return fail(ErrorCode::parse, "The StuffIt folders are too deep");
                }
                ArchiveEntry e;
                e.path = path;
                e.folder = true;
                e.modified = mac_date(be32(&h[80]));
                if (auto ok = add(std::move(e), Fork{base_, 0}, Fork{base_, 0}); !ok) {
                    return ok;
                }
                folders.push_back(path);
                continue;
            }
            if (h[0] == kFolderEnd || h[1] == kFolderEnd) {
                if (!folders.empty()) {
                    folders.pop_back();
                }
                continue;
            }
            Fork resource{base_ + at, be32(&h[92]), be32(&h[84]), static_cast<u8>(h[0] & 0x0F), be16(&h[100]), true};
            Fork data{resource.offset + resource.packed, be32(&h[96]),  be32(&h[88]),
                      static_cast<u8>(h[1] & 0x0F),      be16(&h[102]), true};
            ArchiveEntry e;
            e.path = path;
            e.size = data.size;
            e.resource_size = resource.size;
            e.modified = mac_date(be32(&h[80]));
            e.mac_type = four_cc(&h[66]);
            e.mac_creator = four_cc(&h[70]);
            e.finder_flags = be16(&h[74]);
            e.encrypted = ((h[0] | h[1]) & 0x10) != 0;
            info_.encrypted = info_.encrypted || e.encrypted;
            at += resource.packed + data.packed;
            if (auto ok = add(std::move(e), data, resource); !ok) {
                return ok;
            }
        }
        return {};
    }

    /// Reads the entries of StuffIt 5 and later ("Entry header" of StuffIt5Format). The entries follow each other in
    /// the file; each one names the offset of its parent folder.
    Result<void> load_five(std::span<const u8> head) {
        info_.format = ArchiveFormat::stuffit5;
        const u64 end = std::min<u64>(size_, be32(head.data() + 84));
        u64 at = be32(head.data() + 88);
        std::map<u64, std::string> folders;
        std::vector<u8> h;
        while (at != 0 && at + 48 <= end) {
            h.resize(48);
            if (auto ok = read_at(base_ + at, h); !ok) {
                return ok.error();
            }
            if (be32(h.data()) != kFiveEntryId) {
                return fail(ErrorCode::parse, "A StuffIt 5 entry header has no identifier");
            }
            const u8 version = h[4];
            const u16 header_size = be16(&h[6]);
            const u8 flags = h[9];
            const u32 parent = be32(&h[26]);
            const u16 name_size = be16(&h[30]);
            const u32 data_size = be32(&h[34]);
            if (header_size < 48 || at + header_size > end) {
                return fail(ErrorCode::parse, "A StuffIt 5 entry header is outside the archive");
            }
            h.resize(header_size);
            if (auto ok = read_at(base_ + at, h); !ok) {
                return ok.error();
            }
            // The header CRC-16 is over the header with the CRC field set to zero.
            const u16 header_crc = be16(&h[32]);
            h[32] = 0;
            h[33] = 0;
            if (crc16_arc(h) != header_crc) {
                return fail(ErrorCode::parse, "A StuffIt 5 entry header has a wrong CRC-16");
            }
            const bool folder = (flags & 0x40) != 0;
            const usize name_at = folder ? 48 : 48 + usize{h[47]};
            if (name_at + name_size > header_size) {
                return fail(ErrorCode::parse, "A StuffIt 5 name is outside its header");
            }
            if (folder && data_size == 0xFFFFFFFF) {
                // A marker at the end of a folder.
                at += header_size;
                continue;
            }
            std::string path = five_name(std::span<const u8>(&h[name_at], name_size));
            if (parent != 0) {
                const auto it = folders.find(parent);
                if (it == folders.end()) {
                    return fail(ErrorCode::parse, "A StuffIt 5 entry names a parent folder that is not there");
                }
                path = it->second + "/" + path;
            }
            // The second block ("Second file header"): version 1 has 4 more bytes.
            const u64 second_at = at + header_size;
            std::array<u8, 50> s{};
            if (auto ok = read_padded_at(base_ + second_at, s); !ok) {
                return ok.error();
            }
            const bool has_resource = (be16(&s[0]) & 1U) != 0 && !folder;
            const usize base_size = version == 1 ? 36 : 32;
            const usize second_size = base_size + (has_resource ? 14 : 0);
            ArchiveEntry e;
            e.path = path;
            e.folder = folder;
            e.modified = mac_date(be32(&h[14]));
            if (folder) {
                folders[at] = path;
                if (auto ok = add(std::move(e), Fork{base_, 0}, Fork{base_, 0}); !ok) {
                    return ok;
                }
                at = second_at + second_size;
                continue;
            }
            Fork resource{base_ + second_at + second_size, 0, 0, 0, 0, false};
            if (has_resource) {
                resource.size = be32(&s[base_size]);
                resource.packed = be32(&s[base_size + 4]);
                resource.crc = be16(&s[base_size + 8]);
                resource.method = s[base_size + 12];
                resource.check = resource.method != 15;
            }
            Fork data{resource.offset + resource.packed, be32(&h[38]), data_size, h[46], be16(&h[42]), h[46] != 15};
            e.size = data.size;
            e.resource_size = resource.size;
            e.mac_type = four_cc(&s[4]);
            e.mac_creator = four_cc(&s[8]);
            e.finder_flags = be16(&s[12]);
            e.encrypted = (flags & 0x20) != 0;
            info_.encrypted = info_.encrypted || e.encrypted;
            at = data.offset - base_ + data.packed;
            if (auto ok = add(std::move(e), data, resource); !ok) {
                return ok;
            }
        }
        return {};
    }

    std::unique_ptr<RandomFile> file_;  // The file, or null when the archive is in memory_.
    std::vector<u8> memory_;            // The archive when there is no file.
    u64 base_;
    u64 size_;
    ArchiveOptions options_;
    std::vector<std::array<Fork, 2>> forks_;  // By entry: the data fork, then the resource fork.
    std::vector<u8> cached_;                  // The last expanded fork.
    u64 cached_offset_{~u64{0}};              // The offset of the compressed bytes of cached_.
    std::set<u64> checked_;                   // The stored forks whose CRC-16 was checked.
};

}  // namespace

/// Tells if the first bytes are the header of an old StuffIt archive or the magic string of StuffIt 5.
bool sniff_stuffit(std::span<const u8> head) noexcept {
    if (head.size() >= kFiveMagic.size() && std::memcmp(head.data(), kFiveMagic.data(), kFiveMagic.size()) == 0) {
        return true;
    }
    if (head.size() < 14 || std::memcmp(head.data() + 10, kClassicMagic2.data(), 4) != 0) {
        return false;
    }
    const std::string_view magic(reinterpret_cast<const char*>(head.data()), 4);
    return std::find(kClassicMagics.begin(), kClassicMagics.end(), magic) != kClassicMagics.end();
}

/// Opens a StuffIt archive at a byte offset of a file.
Result<std::unique_ptr<Archive>> open_stuffit(const std::filesystem::path& file, u64 offset, u64 size,
                                              const ArchiveOptions& options) {
    auto opened = RandomFile::open(file);
    if (!opened) {
        return opened.error();
    }
    if (offset > opened.value()->size()) {
        return fail(ErrorCode::parse, "The StuffIt archive is outside the file");
    }
    size = std::min(size, opened.value()->size() - offset);
    return StuffItArchive::open(std::move(opened.value()), offset, size, options);
}

/// Opens a StuffIt archive that is in memory.
Result<std::unique_ptr<Archive>> open_stuffit(std::vector<u8> bytes, const ArchiveOptions& options) {
    return StuffItArchive::open(std::move(bytes), options);
}

}  // namespace dc::fs::detail

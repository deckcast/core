// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/qr_code.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <span>

namespace dc {

namespace {

/// The layout of one version at the error correction level M. The blocks of the second group have one more data byte.
struct Version {
    usize check;        ///< The check bytes of each block.
    usize blocks;       ///< The number of blocks in the first group.
    usize data;         ///< The data bytes of each block in the first group.
    usize long_blocks;  ///< The number of blocks in the second group.
    usize align;        ///< The second position of the alignment patterns, or 0. The first position is always 6.
    usize align_last;   ///< The third position of the alignment patterns, or 0.

    /// Gives the number of data bytes.
    [[nodiscard]] constexpr usize capacity() const noexcept { return blocks * data + long_blocks * (data + 1); }
};

/// Versions 1 to 10, from the tables 9 and E.1 of the standard.
constexpr std::array<Version, 10> versions{{{10, 1, 16, 0, 0, 0},
                                            {16, 1, 28, 0, 18, 0},
                                            {26, 1, 44, 0, 22, 0},
                                            {18, 2, 32, 0, 26, 0},
                                            {24, 2, 43, 0, 30, 0},
                                            {16, 4, 27, 0, 34, 0},
                                            {18, 4, 31, 0, 22, 38},
                                            {22, 2, 38, 2, 24, 42},
                                            {22, 3, 36, 2, 26, 46},
                                            {26, 4, 43, 1, 28, 50}}};

/// Gives the bits of the length field: 8 to version 9, then 16.
constexpr usize length_bits(usize number) noexcept {
    return number < 10 ? 8 : 16;
}

/// Multiplies two numbers of the field GF(256) with the polynomial 11Dh.
constexpr u8 multiply(u8 a, u8 b) noexcept {
    u32 product = 0;
    for (int bit = 7; bit >= 0; --bit) {
        product = (product << 1) ^ ((product >> 7) * 0x11d);
        product ^= ((b >> bit) & 1U) * a;
    }
    return static_cast<u8>(product);
}

/// Calculates the Reed-Solomon check bytes of a block.
std::vector<u8> check_bytes(std::span<const u8> data, usize count) {
    // The generator polynomial, without its first coefficient, which is 1.
    std::vector<u8> generator(count, 0);
    generator.back() = 1;
    u8 root = 1;
    for (usize i = 0; i < count; ++i) {
        for (usize j = 0; j < count; ++j) {
            generator[j] = static_cast<u8>(multiply(generator[j], root) ^ (j + 1 < count ? generator[j + 1] : 0));
        }
        root = multiply(root, 2);
    }
    std::vector<u8> rest(count, 0);
    for (const u8 byte : data) {
        const u8 factor = byte ^ rest.front();
        std::ranges::rotate(rest, rest.begin() + 1);
        rest.back() = 0;
        for (usize j = 0; j < count; ++j) {
            rest[j] ^= multiply(generator[j], factor);
        }
    }
    return rest;
}

/// Writes bits, the highest one first.
class BitWriter {
public:
    /// Adds the lowest bits of a value.
    void put(u32 value, usize count) {
        while (count-- > 0) {
            if (bits_ % 8 == 0) {
                bytes_.push_back(0);
            }
            bytes_.back() = static_cast<u8>(bytes_.back() | (((value >> count) & 1U) << (7 - bits_ % 8)));
            ++bits_;
        }
    }
    /// Gives the number of bits.
    [[nodiscard]] usize bits() const noexcept { return bits_; }
    /// Gives the bytes. The last one can be partial.
    [[nodiscard]] std::vector<u8>& bytes() noexcept { return bytes_; }

private:
    std::vector<u8> bytes_;
    usize bits_{0};
};

/// Gives the data bytes of a text: the byte mode, the length, the text, the end and the fill bytes.
std::vector<u8> data_bytes(std::string_view text, usize number) {
    const usize capacity = versions[number - 1].capacity();
    BitWriter out;
    out.put(0b0100, 4);
    out.put(static_cast<u32>(text.size()), length_bits(number));
    for (const char c : text) {
        out.put(static_cast<u8>(c), 8);
    }
    out.put(0, std::min<usize>(4, capacity * 8 - out.bits()));
    for (u8 fill = 0xec; out.bytes().size() < capacity; fill ^= 0xec ^ 0x11) {
        out.bytes().push_back(fill);
    }
    return std::move(out.bytes());
}

/// Divides the data into blocks, adds the check bytes, and mixes the blocks byte by byte.
std::vector<u8> mixed_bytes(std::span<const u8> data, const Version& version) {
    std::vector<std::span<const u8>> blocks;
    std::vector<std::vector<u8>> checks;
    for (usize i = 0; i < version.blocks + version.long_blocks; ++i) {
        const usize size = version.data + (i < version.blocks ? 0 : 1);
        blocks.push_back(data.first(size));
        checks.push_back(check_bytes(blocks.back(), version.check));
        data = data.subspan(size);
    }
    std::vector<u8> out;
    for (usize i = 0; i <= version.data; ++i) {
        for (const auto& block : blocks) {
            if (i < block.size()) {
                out.push_back(block[i]);
            }
        }
    }
    for (usize i = 0; i < version.check; ++i) {
        for (const auto& check : checks) {
            out.push_back(check[i]);
        }
    }
    return out;
}

/// Adds the remainder of a BCH code below a value, for the format and the version.
constexpr u32 with_bch(u32 value, usize bits, u32 polynomial) noexcept {
    u32 rest = value << bits;
    for (u32 bit = 31; bit >= bits; --bit) {
        if ((rest >> bit) & 1U) {
            rest ^= polynomial << (bit - bits);
        }
    }
    return (value << bits) | rest;
}

/// Tells if a mask changes a module.
constexpr bool masked(usize mask, usize x, usize y) noexcept {
    switch (mask) {
        case 0: return (x + y) % 2 == 0;
        case 1: return y % 2 == 0;
        case 2: return x % 3 == 0;
        case 3: return (x + y) % 3 == 0;
        case 4: return (x / 3 + y / 2) % 2 == 0;
        case 5: return x * y % 2 + x * y % 3 == 0;
        case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
        default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

/// The square of modules while it is made.
class Canvas {
public:
    /// Puts the fixed patterns of a version on an empty square.
    explicit Canvas(usize number) : size(17 + 4 * number), modules(size * size), fixed(size * size) {
        for (usize i = 0; i < size; ++i) {
            set(6, i, i % 2 == 0);
            set(i, 6, i % 2 == 0);
        }
        const auto last = static_cast<s64>(size) - 4;
        rings(3, 3, 4);
        rings(last, 3, 4);
        rings(3, last, 4);
        add_alignment(versions[number - 1]);
        add_format(0);
        if (number >= 7) {
            add_version(static_cast<u32>(number));
        }
    }

    /// Puts the data in columns of two modules, from the right, up and down in turn.
    void add_data(std::span<const u8> bytes) {
        usize bit = 0;
        bool up = true;
        // Column 6 has the timing pattern, so the columns left of it move by one. The last value of right wraps.
        for (usize right = size - 1; right < size; right -= right == 8 ? 3 : 2) {
            for (usize i = 0; i < size; ++i) {
                const usize y = up ? size - 1 - i : i;
                for (const usize x : {right, right - 1}) {
                    if (fixed[y * size + x] == 0 && bit < bytes.size() * 8) {
                        modules[y * size + x] = (bytes[bit / 8] >> (7 - bit % 8)) & 1U;
                        ++bit;
                    }
                }
            }
            up = !up;
        }
    }

    /// Applies a mask to the data. The same mask again removes it.
    void apply(usize mask) {
        for (usize y = 0; y < size; ++y) {
            for (usize x = 0; x < size; ++x) {
                if (fixed[y * size + x] == 0 && masked(mask, x, y)) {
                    modules[y * size + x] ^= 1U;
                }
            }
        }
    }

    /// Writes the level M and the mask next to the finder patterns, two times.
    void add_format(u32 mask) {
        const u32 bits = with_bch(mask, 10, 0x537) ^ 0x5412;
        for (usize i = 0; i < 15; ++i) {
            const bool on = ((bits >> i) & 1U) != 0;
            // The first copy goes round the top left pattern, without the timing pattern.
            const usize near = i < 6 ? i : i + 1;
            if (i < 8) {
                set(8, near, on);
                set(size - 1 - i, 8, on);
            } else {
                set(i == 8 ? 7 : 14 - i, 8, on);
                set(8, size - 15 + i, on);
            }
        }
        set(8, size - 8, true);
    }

    /// Gives the penalty of the standard. The mask with the lowest one is the easiest to read.
    [[nodiscard]] s64 penalty() const {
        s64 total = 0;
        s64 dark = 0;
        for (usize a = 0; a < size; ++a) {
            total += line_penalty(a, false) + line_penalty(a, true);
            for (usize b = 0; b < size; ++b) {
                const u8 m = at(a, b);
                dark += m;
                if (a + 1 < size && b + 1 < size && m == at(a + 1, b) && m == at(a, b + 1) && m == at(a + 1, b + 1)) {
                    total += 3;
                }
            }
        }
        // 10 points for each full 5 percent away from one half.
        const auto all = static_cast<s64>(size * size);
        return total + std::abs(dark * 20 - all * 10) / all * 10;
    }

    usize size;
    std::vector<u8> modules;
    std::vector<u8> fixed;  ///< 1 for a module that has no data.

private:
    /// Gives a module.
    [[nodiscard]] u8 at(usize x, usize y) const noexcept { return modules[y * size + x]; }

    /// Sets a module of a fixed pattern.
    void set(usize x, usize y, bool on) noexcept {
        modules[y * size + x] = on ? 1 : 0;
        fixed[y * size + x] = 1;
    }

    /// Draws square rings around a center. Radius 4 is a finder pattern with its light border, and 2 an alignment
    /// pattern. Parts outside the square are not drawn.
    void rings(s64 center_x, s64 center_y, s64 radius) {
        for (s64 dy = -radius; dy <= radius; ++dy) {
            for (s64 dx = -radius; dx <= radius; ++dx) {
                const s64 x = center_x + dx;
                const s64 y = center_y + dy;
                const s64 ring = std::max(std::abs(dx), std::abs(dy));
                if (x >= 0 && y >= 0 && x < static_cast<s64>(size) && y < static_cast<s64>(size)) {
                    set(static_cast<usize>(x), static_cast<usize>(y), radius == 4 ? ring != 2 && ring != 4 : ring != 1);
                }
            }
        }
    }

    /// Draws the alignment patterns at each pair of positions, but not on a finder pattern.
    void add_alignment(const Version& version) {
        std::vector<usize> places{6};
        for (const usize place : {version.align, version.align_last}) {
            if (place != 0) {
                places.push_back(place);
            }
        }
        const usize last = places.back();
        for (const usize x : places) {
            for (const usize y : places) {
                if (last != 6 && !((x == 6 && y == 6) || (x == 6 && y == last) || (x == last && y == 6))) {
                    rings(static_cast<s64>(x), static_cast<s64>(y), 2);
                }
            }
        }
    }

    /// Writes the number of the version, two times.
    void add_version(u32 number) {
        const u32 bits = with_bch(number, 12, 0x1f25);
        for (usize i = 0; i < 18; ++i) {
            const bool on = ((bits >> i) & 1U) != 0;
            set(size - 11 + i % 3, i / 3, on);
            set(i / 3, size - 11 + i % 3, on);
        }
    }

    /// Gives the penalty of a row or a column: for long runs, and for parts that look like a finder pattern.
    [[nodiscard]] s64 line_penalty(usize line, bool column) const {
        s64 total = 0;
        s64 run = 0;
        u32 recent = 0;
        for (usize i = 0; i < size; ++i) {
            const u8 m = column ? at(line, i) : at(i, line);
            run = i > 0 && m == (recent & 1U) ? run + 1 : 1;
            total += run == 5 ? 3 : run > 5 ? 1 : 0;
            recent = ((recent << 1) | m) & 0x7ff;
            if (i >= 10 && (recent == 0b10111010000 || recent == 0b00001011101)) {
                total += 40;
            }
        }
        return total;
    }
};

}  // namespace

/// Tries all the masks, as the standard tells.
Result<QrCode> QrCode::make(std::string_view text) {
    if (text.empty() || text.size() > max_text) {
        return fail(ErrorCode::invalid_argument, "The text of the QR code is empty or too long.");
    }
    usize number = 1;
    while (4 + length_bits(number) + text.size() * 8 > versions[number - 1].capacity() * 8) {
        ++number;
    }
    Canvas canvas(number);
    canvas.add_data(mixed_bytes(data_bytes(text, number), versions[number - 1]));
    u32 best = 0;
    s64 lowest = std::numeric_limits<s64>::max();
    for (u32 mask = 0; mask < 8; ++mask) {
        canvas.add_format(mask);
        canvas.apply(mask);
        if (const s64 penalty = canvas.penalty(); penalty < lowest) {
            lowest = penalty;
            best = mask;
        }
        canvas.apply(mask);
    }
    canvas.add_format(best);
    canvas.apply(best);
    return QrCode(canvas.size, std::move(canvas.modules));
}

}  // namespace dc

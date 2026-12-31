// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/efm.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>

#include "efm_table.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace dc::analog {

namespace {

/// The channel bits of a frame.
constexpr u32 kFrameBits = 588;
/// The channel bits before the sub-channel symbol: the sync pattern and three merging bits.
constexpr u32 kHeaderBits = 27;
/// The channel bits of a symbol with its merging bits.
constexpr u32 kSymbolBits = 17;
/// The frames without a sync pattern after which the framer searches again.
constexpr u32 kMaxMissed = 12;
/// The frames in a section.
constexpr u32 kSectionFrames = 98;
/// The blocks that the decoder keeps for the sections: the delay and one section, and some more.
constexpr usize kHistory = 256;

/// The two patterns that mark the start of a section in the sub-channel.
constexpr u16 kPattern0 = 0b00100000000001;
constexpr u16 kPattern1 = 0b00000000010010;

/// Makes the table from 14 channel bits to a value, or to a mark of EfmFrame.
constexpr std::array<u16, 1U << 14U> make_symbol_table() {
    std::array<u16, 1U << 14U> table{};
    table.fill(EfmFrame::kBad);
    for (u16 value = 0; value < 256; ++value) {
        table[detail::kEfmTable[value]] = value;
    }
    table[kPattern0] = EfmFrame::kSync0;
    table[kPattern1] = EfmFrame::kSync1;
    return table;
}

/// Gives the table from channel bits to values.
const std::array<u16, 1U << 14U>& symbol_table() {
    static const std::array<u16, 1U << 14U> table = make_symbol_table();
    return table;
}

/// The numbers of the field GF(256) with the polynomial x^8 + x^4 + x^3 + x^2 + 1.
struct Field {
    std::array<u8, 512> power{};  ///< The powers of the element 2, two times in a row.
    std::array<u8, 256> log{};    ///< The exponent of each element. The value for 0 has no meaning.
};

/// Makes the numbers of the field.
constexpr Field make_field() {
    Field field;
    u32 value = 1;
    for (u32 i = 0; i < 255; ++i) {
        field.power[i] = field.power[i + 255] = static_cast<u8>(value);
        field.log[value] = static_cast<u8>(i);
        value <<= 1U;
        if ((value & 0x100U) != 0) {
            value ^= 0x11DU;
        }
    }
    return field;
}

constexpr Field kField = make_field();

/// Multiplies two elements.
u8 multiply(u8 a, u8 b) noexcept {
    return a == 0 || b == 0 ? u8{0} : kField.power[usize{kField.log[a]} + kField.log[b]];
}

/// Divides an element by an element that is not 0.
u8 divide(u8 a, u8 b) noexcept {
    return a == 0 ? u8{0} : kField.power[usize{kField.log[a]} + 255 - kField.log[b]];
}

/// The four syndromes of a code word. All of them are 0 when the word is correct.
using Syndromes = std::array<u8, 4>;

/// Calculates the syndromes of a word. The last symbol has the location 1.
Syndromes syndromes_of(std::span<const u8> word) noexcept {
    Syndromes out{};
    for (const u8 symbol : word) {
        out[0] = static_cast<u8>(out[0] ^ symbol);
        for (usize i = 1; i < 4; ++i) {
            out[i] = static_cast<u8>((out[i] == 0 ? 0 : kField.power[usize{kField.log[out[i]]} + i]) ^ symbol);
        }
    }
    return out;
}

/// An error in a word: its place and the value to add.
struct Fix {
    usize place{0};
    u8 value{0};
};

/// Finds one error. Gives no value when the syndromes do not fit one error.
std::optional<Fix> find_one(const Syndromes& s, usize length) noexcept {
    if (s[0] == 0 || s[1] == 0 || multiply(s[1], s[1]) != multiply(s[0], s[2]) ||
        multiply(s[2], s[2]) != multiply(s[1], s[3])) {
        return std::nullopt;
    }
    const usize location = kField.log[divide(s[1], s[0])];
    if (location >= length) {
        return std::nullopt;
    }
    return Fix{length - 1 - location, s[0]};
}

/// Finds two errors. Gives no value when the syndromes do not fit two errors.
std::optional<std::array<Fix, 2>> find_two(const Syndromes& s, usize length) noexcept {
    const auto a = static_cast<u8>(multiply(s[1], s[1]) ^ multiply(s[0], s[2]));
    const auto b = static_cast<u8>(multiply(s[1], s[2]) ^ multiply(s[0], s[3]));
    const auto c = static_cast<u8>(multiply(s[2], s[2]) ^ multiply(s[1], s[3]));
    if (a == 0 || c == 0) {
        return std::nullopt;
    }
    // The locations are the roots of a x² + b x + c.
    std::array<usize, 2> roots{};
    usize count = 0;
    for (usize i = 0; i < length && count < 2; ++i) {
        const u8 x = kField.power[i];
        if ((multiply(a, multiply(x, x)) ^ multiply(b, x) ^ c) == 0) {
            roots[count++] = i;
        }
    }
    if (count != 2) {
        return std::nullopt;
    }
    const u8 x0 = kField.power[roots[0]];
    const u8 x1 = kField.power[roots[1]];
    const u8 e0 = divide(static_cast<u8>(s[1] ^ multiply(s[0], x1)), static_cast<u8>(x0 ^ x1));
    const auto e1 = static_cast<u8>(s[0] ^ e0);
    if (e0 == 0 || e1 == 0) {
        return std::nullopt;
    }
    return std::array<Fix, 2>{Fix{length - 1 - roots[0], e0}, Fix{length - 1 - roots[1], e1}};
}

/// Calculates the values at known places: one to four erasures.
/// @param word    The word. The function corrects it.
/// @param s       Its syndromes.
/// @param places  The places of the erasures.
/// @return false when the word is still wrong.
bool fill_erasures(std::span<u8> word, const Syndromes& s, std::span<const usize> places) noexcept {
    const usize count = places.size();
    // The equations sum(value * location^row) = s[row], solved by elimination.
    std::array<std::array<u8, 5>, 4> m{};
    for (usize row = 0; row < count; ++row) {
        for (usize column = 0; column < count; ++column) {
            const usize location = word.size() - 1 - places[column];
            m[row][column] = kField.power[(location * row) % 255];
        }
        m[row][count] = s[row];
    }
    for (usize pivot = 0; pivot < count; ++pivot) {
        usize best = pivot;
        while (best < count && m[best][pivot] == 0) {
            ++best;
        }
        if (best == count) {
            return false;
        }
        std::swap(m[pivot], m[best]);
        const u8 head = m[pivot][pivot];
        for (u8& value : m[pivot]) {
            value = divide(value, head);
        }
        for (usize row = 0; row < count; ++row) {
            const u8 factor = m[row][pivot];
            if (row == pivot || factor == 0) {
                continue;
            }
            for (usize column = pivot; column <= count; ++column) {
                m[row][column] = static_cast<u8>(m[row][column] ^ multiply(factor, m[pivot][column]));
            }
        }
    }
    for (usize i = 0; i < count; ++i) {
        word[places[i]] = static_cast<u8>(word[places[i]] ^ m[i][count]);
    }
    return syndromes_of(word) == Syndromes{};
}

/// The place of each output byte in the symbols of a C2 word (IEC 60908, figure 13), high byte first. The words 2, 3,
/// 6, 7, 10 and 11 come from the second half and have a delay of two frames.
constexpr std::array<u8, 24> kOutputOrder = {0,  1,  6,  7,  16, 17, 22, 23, 2,  3,  8,  9,
                                             18, 19, 24, 25, 4,  5,  10, 11, 20, 21, 26, 27};

/// Tells if the CRC of a Q sub-channel is correct.
bool good_crc(std::span<const u8, 12> q) noexcept {
    return fs::cd_crc16(q.first(10)) == static_cast<u16>((q[10] << 8U) | q[11]);
}

/// Tells if a byte is a number in BCD.
constexpr bool is_bcd(u8 byte) noexcept {
    return (byte & 0x0FU) <= 9 && (byte >> 4U) <= 9;
}

/// Tells if an ADR value marks a position. An NTSC LaserDisc has 4 in place of 1.
constexpr bool is_position_adr(u8 byte) noexcept {
    return (byte & 0x0FU) == 1 || (byte & 0x0FU) == 4;
}

}  // namespace

/// Keeps the sink and the numbers.
EfmFramer::EfmFramer(Sink sink, EfmStatistics& statistics) : sink_(std::move(sink)), statistics_(statistics) {
    edges_.push_back(0);
}

/// Adds the edges, then decodes each frame that has its next sync pattern in the memory.
void EfmFramer::feed(std::span<const u8> t_values) {
    u32 end = edges_.back();
    for (const u8 value : t_values) {
        end += value & 0x0FU;
        edges_.push_back(end);
    }
    // A sync pattern is two lengths of 11 bits. No symbol makes this pattern.
    const auto is_sync = [this](usize i, u32 tolerance) {
        const auto near = [tolerance](u32 length) { return length + tolerance >= 11 && length <= 11 + tolerance; };
        return near(edges_[i + 1] - edges_[i]) && near(edges_[i + 2] - edges_[i + 1]);
    };
    usize first = 0;
    for (;;) {
        if (!locked_) {
            while (first + 2 < edges_.size() && !is_sync(first, 0)) {
                ++first;
            }
            if (first + 2 >= edges_.size()) {
                break;
            }
            locked_ = true;
            missed_ = 0;
        }
        // The next frame starts near 588 bits after this one. A wrong T-value moves it by some bits.
        const u32 want = edges_[first] + kFrameBits;
        if (edges_.back() < want + 40) {
            break;
        }
        const auto from = static_cast<usize>(
            std::lower_bound(edges_.begin() + static_cast<std::ptrdiff_t>(first), edges_.end(), want - 12) -
            edges_.begin());
        usize next = 0;
        u32 best = ~0U;
        for (usize i = from; i + 2 < edges_.size() && edges_[i] <= want + 12; ++i) {
            const u32 distance = edges_[i] > want ? edges_[i] - want : want - edges_[i];
            // An exact pattern can be some bits away. A pattern with a wrong length must be at its place.
            const u32 cost = is_sync(i, 0)                    ? distance
                             : is_sync(i, 1) && distance <= 2 ? 100 + distance
                                                              : 200 + distance;
            if (cost < best) {
                best = cost;
                next = i;
            }
        }
        decode_frame(first);
        if (best >= 200) {
            ++statistics_.lost_syncs;
            if (next == 0 || ++missed_ > kMaxMissed) {
                locked_ = false;
                ++first;
                continue;
            }
        } else {
            missed_ = 0;
        }
        first = next;
    }
    // Keep the edges of the frame that is not complete, and count from its first edge.
    first = std::min(first, edges_.size() - 1);
    const u32 base = edges_[first];
    edges_.erase(edges_.begin(), edges_.begin() + static_cast<std::ptrdiff_t>(first));
    for (u32& edge : edges_) {
        edge -= base;
    }
}

/// Puts the edges into channel bits, and looks up the pattern of each symbol.
void EfmFramer::decode_frame(usize first) {
    std::array<u16, 33> patterns{};
    const u32 base = edges_[first];
    for (usize i = first + 1; i < edges_.size(); ++i) {
        const u32 bit = edges_[i] - base;
        if (bit >= kFrameBits) {
            break;
        }
        if (bit >= kHeaderBits) {
            const u32 place = (bit - kHeaderBits) % kSymbolBits;
            if (place < 14) {
                u16& pattern = patterns[(bit - kHeaderBits) / kSymbolBits];
                pattern = static_cast<u16>(pattern | (1U << (13U - place)));
            }
        }
    }
    const auto& table = symbol_table();
    EfmFrame frame;
    frame.subcode = table[patterns[0]];
    for (usize i = 0; i < 32; ++i) {
        const u16 value = table[patterns[i + 1]];
        if (value > 0xFF) {
            frame.bad |= 1U << i;
            ++statistics_.bad_symbols;
        } else {
            frame.symbols[i] = static_cast<u8>(value);
        }
    }
    ++statistics_.frames;
    sink_(frame);
}

/// Does the steps of the standard in order: the delay of one frame, C1, the long delays, C2, and the delay of two
/// frames.
CircBlock CircDecoder::decode(const EfmFrame& frame) {
    // C1. The encoder delays the symbols 0, 2, 4 ... by one frame, so the other symbols wait for them here.
    std::array<Symbol, 32> now{};
    for (usize i = 0; i < 32; ++i) {
        const bool inverted = (i >= 12 && i < 16) || i >= 28;
        now[i].value = static_cast<u8>(frame.symbols[i] ^ (inverted ? 0xFFU : 0U));
        now[i].state = (frame.bad >> i & 1U) != 0 ? 2 : 0;
    }
    std::array<u8, 32> word{};
    std::array<usize, 4> places{};
    usize erased = 0;
    for (usize i = 0; i < 32; ++i) {
        const Symbol symbol = i % 2 != 0 ? previous_[i] : now[i];
        word[i] = symbol.value;
        if (symbol.state != 0) {
            if (erased < 4) {
                places[erased] = i;
            }
            ++erased;
        }
    }
    previous_ = now;
    u8 state = 0;
    const Syndromes s = syndromes_of(word);
    if (s != Syndromes{}) {
        // One error leaves enough checks to trust the result. After more errors, C2 must confirm the bytes.
        if (const auto one = find_one(s, word.size())) {
            word[one->place] = static_cast<u8>(word[one->place] ^ one->value);
        } else if (const auto two = find_two(s, word.size())) {
            for (const Fix& fix : *two) {
                word[fix.place] = static_cast<u8>(word[fix.place] ^ fix.value);
            }
            state = 1;
        } else {
            state = erased >= 1 && erased <= 3 && fill_erasures(word, s, std::span(places).first(erased)) ? 1 : 2;
        }
        ++(state == 2 ? statistics_.c1_failed : statistics_.c1_corrected);
    }
    auto& row = delay_[frame_ % kRows];
    for (usize i = 0; i < 28; ++i) {
        row[i] = {word[i], state};
    }

    // C2. Symbol i waits for (27 - i) * 4 frames.
    std::array<u8, 28> second{};
    std::array<u8, 28> states{};
    std::array<usize, 28> doubtful{};
    usize doubts = 0;
    usize bads = 0;
    for (usize i = 0; i < 28; ++i) {
        const u64 age = (27 - i) * 4;
        const Symbol symbol = age <= frame_ ? delay_[(frame_ - age) % kRows][i] : Symbol{};
        second[i] = symbol.value;
        states[i] = symbol.state;
        bads += symbol.state == 2 ? 1 : 0;
        if (symbol.state != 0) {
            doubtful[doubts++] = i;
        }
    }
    bool good = true;
    if (const Syndromes c2 = syndromes_of(second); c2 != Syndromes{}) {
        good = false;
        const auto one = find_one(c2, second.size());
        if (one && (states[one->place] != 0 || doubts <= 2)) {
            second[one->place] = static_cast<u8>(second[one->place] ^ one->value);
            good = true;
        }
        if (!good) {
            // The places with a state that is not good are the errors, or the places that failed when there are too
            // many.
            std::array<usize, 4> erasures{};
            usize count = 0;
            if (doubts <= 4) {
                count = doubts;
                std::copy_n(doubtful.begin(), doubts, erasures.begin());
            } else if (bads <= 4) {
                for (usize i = 0; i < doubts; ++i) {
                    if (states[doubtful[i]] == 2) {
                        erasures[count++] = doubtful[i];
                    }
                }
            }
            std::array<u8, 28> trial = second;
            if (count > 0 && fill_erasures(trial, c2, std::span(erasures).first(count))) {
                second = trial;
                good = true;
            } else if (const auto two = find_two(c2, second.size());
                       two && states[(*two)[0].place] != 0 && states[(*two)[1].place] != 0) {
                for (const Fix& fix : *two) {
                    second[fix.place] = static_cast<u8>(second[fix.place] ^ fix.value);
                }
                good = true;
            }
        }
        ++(good ? statistics_.c2_corrected : statistics_.c2_failed);
    } else if (frame_ < 108) {
        good = false;  // Not all the symbols are there.
    }

    // The words of the first half go out now. The words of the second half wait for two frames.
    auto& words = words_[static_cast<usize>(frame_ % words_.size())];
    for (usize i = 0; i < 24; ++i) {
        const u8 place = kOutputOrder[i];
        words[i] = {second[place], static_cast<u8>(good ? 0 : std::max<u8>(states[place], doubts > 0 ? u8{0} : u8{1}))};
    }
    const auto& old = words_[static_cast<usize>((frame_ + 1) % words_.size())];
    CircBlock out;
    for (usize i = 0; i < 24; ++i) {
        const bool waits = kOutputOrder[i] >= 16;
        const Symbol& symbol = waits ? old[i] : words[i];
        const usize to = i ^ 1U;  // The low byte of a sample is the first byte.
        out.bytes[to] = symbol.value;
        out.bad |= (symbol.state != 0 ? 1U : 0U) << to;
    }
    ++frame_;
    return out;
}

/// Accepts ADR 1 and ADR 4 with a correct CRC.
std::optional<DigitalPosition> decode_position(std::span<const u8, 12> q) noexcept {
    if (!is_position_adr(q[0]) || q[1] == 0 || !good_crc(q)) {
        return std::nullopt;
    }
    for (const usize i : {2U, 3U, 4U, 5U, 7U, 8U, 9U}) {
        if (!is_bcd(q[i])) {
            return std::nullopt;
        }
    }
    DigitalPosition out;
    out.control = q[0] >> 4U;
    out.track = is_bcd(q[1]) ? static_cast<u8>(fs::from_bcd(q[1])) : q[1];
    out.index = static_cast<u8>(fs::from_bcd(q[2]));
    out.relative = fs::frames_of({q[3], q[4], q[5]});
    out.absolute = fs::frames_of({q[7], q[8], q[9]});
    return out;
}

/// Accepts only the track number 0, which is the lead-in.
std::optional<DigitalTocEntry> decode_toc_entry(std::span<const u8, 12> q) noexcept {
    if (!is_position_adr(q[0]) || q[1] != 0 || !good_crc(q)) {
        return std::nullopt;
    }
    DigitalTocEntry out;
    out.control = q[0] >> 4U;
    out.point = is_bcd(q[2]) ? static_cast<u8>(fs::from_bcd(q[2])) : q[2];
    out.minute = static_cast<u8>(fs::from_bcd(q[7]));
    out.second = static_cast<u8>(fs::from_bcd(q[8]));
    out.frame = static_cast<u8>(fs::from_bcd(q[9]));
    return out;
}

/// Connects the framer to on_frame().
DigitalDecoder::DigitalDecoder(BlockSink blocks, SectionSink sections)
    : circ_(statistics_),
      blocks_(std::move(blocks)),
      sections_(std::move(sections)),
      history_(kHistory),
      framer_([this](const EfmFrame& frame) { on_frame(frame); }, statistics_) {}

/// Corrects the frame, keeps the block, and gives the sections that are complete.
void DigitalDecoder::on_frame(const EfmFrame& frame) {
    const CircBlock block = circ_.decode(frame);
    history_[frame_ % kHistory] = block;
    if (blocks_) {
        blocks_(block);
    }
    add_subcode(frame.subcode);
    // The data of a section leaves the error correction later than its sub-channel.
    while (!pending_.empty() && pending_.front().first_frame + CircDecoder::kDelay + kSectionFrames <= frame_ + 1) {
        emit(pending_.front());
        pending_.erase(pending_.begin());
    }
    ++frame_;
}

/// Counts from mark to mark. It stays aligned when one mark is damaged.
void DigitalDecoder::add_subcode(u16 symbol) {
    const bool mark = last_symbol_ == EfmFrame::kSync0 && symbol == EfmFrame::kSync1;
    last_symbol_ = symbol;
    if (mark && place_ != 1) {
        // The marks are not where they must be: a new start of the sections.
        aligned_ = true;
        place_ = 1;
        subcode_[0] = EfmFrame::kSync0;
    }
    if (!aligned_) {
        return;
    }
    if (place_ == 1) {
        const bool marked = subcode_[0] == EfmFrame::kSync0 || symbol == EfmFrame::kSync1;
        bad_marks_ = marked ? 0 : bad_marks_ + 1;
        if (bad_marks_ > 10) {
            aligned_ = false;
            place_ = 0;
            return;
        }
    }
    subcode_[place_++] = symbol;
    if (place_ < kSectionFrames) {
        return;
    }
    place_ = 0;
    ++statistics_.sections;
    if (!sections_) {
        return;
    }
    PendingSection pending;
    pending.first_frame = frame_ + 1 - kSectionFrames;
    for (usize i = 0; i < 96; ++i) {
        pending.subcode[i] = subcode_[i + 2] > 0xFF ? u8{0} : static_cast<u8>(subcode_[i + 2]);
    }
    pending_.push_back(pending);
}

/// Joins the 98 blocks of the section with its sub-channel.
void DigitalDecoder::emit(const PendingSection& pending) {
    DigitalSection out;
    for (usize i = 0; i < kSectionFrames; ++i) {
        const CircBlock& block = history_[(pending.first_frame + CircDecoder::kDelay + i) % kHistory];
        std::copy(block.bytes.begin(), block.bytes.end(), out.data.begin() + static_cast<std::ptrdiff_t>(24 * i));
        for (usize k = 0; k < 24; ++k) {
            out.bad[24 * i + k] = static_cast<u8>(block.bad >> k & 1U);
        }
        out.bad_bytes += static_cast<u32>(std::popcount(block.bad));
    }
    out.subcode = pending.subcode;
    for (usize i = 0; i < 96; ++i) {
        out.q[i / 8] = static_cast<u8>((out.q[i / 8] * 2U) | ((pending.subcode[i] >> 6U) & 1U));
    }
    out.position = decode_position(out.q);
    out.toc = decode_toc_entry(out.q);
    statistics_.good_q += good_crc(out.q) ? 1U : 0U;
    sections_(out);
}

}  // namespace dc::analog

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/cd/ctdb.hpp"

#include "ctdb_rs.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>

namespace dc::cd {

namespace {

/// The bytes of one stereo sample.
constexpr std::int64_t kSampleBytes = 4;

/// The bytes of the window.
constexpr std::int64_t kWindowBytes = std::int64_t{ctdb_window_samples} * kSampleBytes;

/// The reflected polynomial of the CRC-32.
constexpr std::uint32_t kPoly = 0xEDB88320U;

/// The lookup server. It also answers on plain HTTP (db.cuetools.net).
constexpr const char* kLookupBase = "https://db.cue.tools/lookup2.php?version=3&ctdb=1&fuzzy=1&metadata=none&toc=";

/// The submission address on the same server.
constexpr const char* kSubmitUrl = "https://db.cue.tools/submit2.php";

/// The words of one row, as a 64-bit value.
constexpr std::int64_t kStride = ctdb_stride_words;

/// The largest shift of the repair: the shifted column must stay in the next or the previous column.
constexpr std::int32_t kMaxRepairShift = ctdb_window_samples - 1;

/// The Base64 alphabet (RFC 4648).
constexpr std::string_view kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// Makes the byte table of the reflected CRC-32.
constexpr std::array<std::uint32_t, 256> make_table() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? (c >> 1U) ^ kPoly : c >> 1U;
        }
        t[i] = c;
    }
    return t;
}

constexpr auto kTable = make_table();

/// Adds one byte to a CRC state.
constexpr std::uint32_t feed(std::uint32_t state, std::uint8_t byte) noexcept {
    return (state >> 8U) ^ kTable[(state ^ byte) & 0xFFU];
}

/// Multiplies two polynomials modulo the CRC polynomial, in the reflected form (bit 31 is x^0).
std::uint32_t mul_mod(std::uint32_t a, std::uint32_t b) noexcept {
    std::uint32_t m = 1U << 31U;
    std::uint32_t p = 0;
    while (m != 0) {
        if ((a & m) != 0) {
            p ^= b;
        }
        m >>= 1U;
        b = (b & 1U) != 0 ? (b >> 1U) ^ kPoly : b >> 1U;
    }
    return p;
}

/// Gives x^(8n) modulo the CRC polynomial: the effect of n zero bytes on a CRC state.
std::uint32_t x_pow_bytes(std::uint64_t n) noexcept {
    std::uint32_t power = 1U << 30U;  // x^1.
    for (int k = 0; k < 3; ++k) {
        power = mul_mod(power, power);  // x^8 after three squares.
    }
    std::uint32_t p = 1U << 31U;  // x^0.
    while (n != 0) {
        if ((n & 1U) != 0) {
            p = mul_mod(power, p);
        }
        power = mul_mod(power, power);
        n >>= 1U;
    }
    return p;
}

/// Gives the CRC state after n zero bytes from a state.
std::uint32_t shift_state(std::uint32_t state, std::uint64_t n) noexcept {
    return mul_mod(x_pow_bytes(n), state);
}

/// Copies the part of the bytes at pos into a buffer that covers [first, first + buffer size).
void copy_overlap(std::vector<std::uint8_t>& buffer, std::int64_t first, std::int64_t pos,
                  std::span<const std::uint8_t> bytes) {
    const std::int64_t lo = std::max(first, pos);
    const std::int64_t hi =
        std::min(first + static_cast<std::int64_t>(buffer.size()), pos + static_cast<std::int64_t>(bytes.size()));
    if (lo < hi) {
        std::memcpy(buffer.data() + (lo - first), bytes.data() + (lo - pos), static_cast<std::size_t>(hi - lo));
    }
}

/// Gives the value of an attribute in the text of an XML tag, with the five XML entities decoded.
std::string attribute(std::string_view tag, std::string_view name) {
    std::size_t at = 0;
    while ((at = tag.find(name, at)) != std::string_view::npos) {
        const bool start_ok = at > 0 && (tag[at - 1] == ' ' || tag[at - 1] == '\t' || tag[at - 1] == '\n');
        const std::size_t eq = at + name.size();
        if (start_ok && eq + 1 < tag.size() && tag[eq] == '=' && (tag[eq + 1] == '"' || tag[eq + 1] == '\'')) {
            const char quote = tag[eq + 1];
            const std::size_t end = tag.find(quote, eq + 2);
            if (end == std::string_view::npos) {
                return {};
            }
            std::string raw(tag.substr(eq + 2, end - eq - 2));
            std::string out;
            for (std::size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '&') {
                    static constexpr std::pair<std::string_view, char> kEntities[] = {
                        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
                    bool done = false;
                    for (const auto& [text, c] : kEntities) {
                        if (std::string_view(raw).substr(i, text.size()) == text) {
                            out += c;
                            i += text.size() - 1;
                            done = true;
                            break;
                        }
                    }
                    if (done) {
                        continue;
                    }
                }
                out += raw[i];
            }
            return out;
        }
        at = eq;
    }
    return {};
}

/// Reads a hexadecimal 32-bit value. Gives nothing for bad text.
std::optional<std::uint32_t> hex32(std::string_view text) {
    std::uint32_t v = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, v, 16);
    if (ec != std::errc{} || ptr != end || text.empty()) {
        return std::nullopt;
    }
    return v;
}

/// Reads a decimal value, or 0.
std::int64_t decimal(std::string_view text) {
    std::int64_t v = 0;
    (void)std::from_chars(text.data(), text.data() + text.size(), v);
    return v;
}

/// Encodes bytes as Base64 with padding.
std::string to_base64(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, bytes.size() - i);
        std::uint32_t v = std::uint32_t{bytes[i]} << 16U;
        if (n > 1) {
            v |= std::uint32_t{bytes[i + 1]} << 8U;
        }
        if (n > 2) {
            v |= bytes[i + 2];
        }
        out += kBase64[(v >> 18U) & 63U];
        out += kBase64[(v >> 12U) & 63U];
        out += n > 1 ? kBase64[(v >> 6U) & 63U] : '=';
        out += n > 2 ? kBase64[v & 63U] : '=';
    }
    return out;
}

/// Decodes Base64 text with or without padding. Gives nothing for a bad character.
std::optional<std::vector<std::uint8_t>> from_base64(std::string_view text) {
    while (!text.empty() && text.back() == '=') {
        text.remove_suffix(1);
    }
    std::vector<std::uint8_t> out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : text) {
        const auto at = kBase64.find(c);
        if (at == std::string_view::npos) {
            return std::nullopt;
        }
        acc = (acc << 6U) | static_cast<std::uint32_t>(at);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((acc >> static_cast<unsigned>(bits)) & 0xFFU));
        }
    }
    return out;
}

/// Reads 16-bit little-endian values.
std::vector<std::uint16_t> words_le(std::span<const std::uint8_t> bytes) {
    std::vector<std::uint16_t> out(bytes.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8U));
    }
    return out;
}

/// Gives the CRC state (zero start, no final value) of two bytes followed by n zero bytes.
std::uint32_t word_crc(std::uint16_t value, std::uint64_t after) noexcept {
    std::uint32_t c = feed(0, static_cast<std::uint8_t>(value & 0xFFU));
    c = feed(c, static_cast<std::uint8_t>(value >> 8U));
    return shift_state(c, after);
}

}  // namespace

/// Writes the LBA of each track ("-" for data) and the lead-out.
std::string ctdb_toc(const Toc& toc) {
    std::string out;
    for (const auto& t : toc.tracks) {
        if (!t.audio) {
            out += '-';
        }
        out += std::to_string(t.lba);
        out += ':';
    }
    out += std::to_string(toc.leadout);
    return out;
}

/// Adds the TOC to the lookup address.
std::string ctdb_lookup_url(const Toc& toc) {
    return kLookupBase + ctdb_toc(toc);
}

/// Finds the root element ctdb, then each entry element and its attributes.
Result<CtdbData> parse_ctdb_response(std::string_view xml) {
    if (xml.find("<ctdb") == std::string_view::npos) {
        return fail(ErrorCode::parse, "The CTDB answer is not CTDB XML");
    }
    CtdbData data;
    std::size_t at = 0;
    while ((at = xml.find("<entry", at)) != std::string_view::npos) {
        const std::size_t end = xml.find('>', at);
        if (end == std::string_view::npos) {
            return fail(ErrorCode::parse, "The CTDB answer has an entry that does not end");
        }
        const auto tag = xml.substr(at, end - at);
        at = end;
        CtdbEntry e;
        e.toc = attribute(tag, "toc");
        if (e.toc.empty()) {
            continue;
        }
        e.id = decimal(attribute(tag, "id"));
        e.confidence = static_cast<int>(decimal(attribute(tag, "confidence")));
        e.crc32 = hex32(attribute(tag, "crc32")).value_or(0);
        e.parity_url = attribute(tag, "hasparity");
        e.has_parity = !e.parity_url.empty();
        e.npar = static_cast<int>(decimal(attribute(tag, "npar")));
        e.stride = static_cast<std::int32_t>(decimal(attribute(tag, "stride")));
        if (const auto syn = from_base64(attribute(tag, "syndrome")); syn && syn->size() >= 2) {
            e.syndrome = words_le(*syn);
            e.syndrome.resize(std::min<std::size_t>(e.syndrome.size(), ctdb_max_parity));
        } else if (const auto par = from_base64(attribute(tag, "parity")); par && par->size() >= 2) {
            // The old form: the parity of the first column. Its syndromes give the same check.
            const auto p = words_le(*par);
            std::array<std::uint16_t, ctdb_max_parity> r{};
            const std::size_t n = std::min<std::size_t>(p.size(), ctdb_max_parity);
            std::copy_n(p.begin(), n, r.begin());
            e.syndrome.assign(n, 0);
            detail::rs_syndromes(r, static_cast<int>(n), e.syndrome);
        }
        if (e.npar == 0) {
            e.npar = static_cast<int>(e.syndrome.size());
        }
        const auto crcs = attribute(tag, "trackcrcs");
        std::string_view rest(crcs);
        while (!rest.empty()) {
            const auto space = rest.find(' ');
            const auto item = rest.substr(0, space);
            if (!item.empty()) {
                const auto v = hex32(item);
                if (!v) {
                    e.track_crcs.clear();
                    break;
                }
                e.track_crcs.push_back(*v);
            }
            rest = space == std::string_view::npos ? std::string_view{} : rest.substr(space + 1);
        }
        data.entries.push_back(std::move(e));
    }
    data.found = !data.entries.empty();
    return data;
}

/// Finds the byte range of the checksum of each audio track of the first session, and of the disc.
CtdbAccumulator::CtdbAccumulator(const Toc& toc, bool syndromes) : toc_text_(ctdb_toc(toc)) {
    const auto audio = toc.audio_tracks();
    if (audio.empty()) {
        return;
    }
    const std::int32_t first = toc.tracks[audio.front()].lba;
    const std::int64_t samples = std::int64_t{toc.audio_leadout() - first} * 588;
    total_bytes_ = samples * kSampleBytes;
    const std::int64_t r = samples % ctdb_window_samples;
    const auto setup = [](Track& t, std::int64_t a, std::int64_t b) {
        t.a = a;
        t.b = b;
        t.usable = t.b - t.a >= 2 * kWindowBytes;
        if (t.usable) {
            t.head.assign(static_cast<std::size_t>(2 * kWindowBytes), 0);
            t.tail.assign(static_cast<std::size_t>(2 * kWindowBytes), 0);
        }
    };
    for (std::size_t k = 0; k < audio.size(); ++k) {
        Track t;
        t.number = toc.tracks[audio[k]].number;
        const std::int64_t start = std::int64_t{toc.tracks[audio[k]].lba - first} * 588;
        const std::int64_t end = k + 1 < audio.size() ? std::int64_t{toc.tracks[audio[k + 1]].lba - first} * 588
                                                      : samples - ctdb_window_samples - r;
        setup(t, (k == 0 ? ctdb_window_samples : start) * kSampleBytes, end * kSampleBytes);
        tracks_.push_back(std::move(t));
    }
    setup(disc_, kWindowBytes, (samples - ctdb_window_samples - r) * kSampleBytes);
    total_words_ = samples * 2;
    rows_ = total_words_ / kStride - 2;
    if (syndromes && rows_ >= 1) {
        remainders_.assign(static_cast<std::size_t>(kStride), {});
        head_words_.assign(static_cast<std::size_t>(2 * kStride), 0);
        tail_first_ = rows_ * kStride;
        tail_words_.assign(static_cast<std::size_t>(total_words_ - tail_first_), 0);
    }
}

/// Adds the part of the bytes in the core of each track to its CRC, and keeps the edges.
void CtdbAccumulator::add(std::span<const std::uint8_t> audio) {
    const std::int64_t pos = position_;
    const std::int64_t end = std::min(pos + static_cast<std::int64_t>(audio.size()), total_bytes_);
    if (end <= pos) {
        return;
    }
    audio = audio.first(static_cast<std::size_t>(end - pos));
    for (auto& t : tracks_) {
        if (!t.usable) {
            continue;
        }
        const std::int64_t lo = std::max(pos, t.a + kWindowBytes);
        const std::int64_t hi = std::min(end, t.b - kWindowBytes);
        if (lo < hi) {
            t.core.update(audio.subspan(static_cast<std::size_t>(lo - pos), static_cast<std::size_t>(hi - lo)));
        }
        copy_overlap(t.head, t.a - kWindowBytes, pos, audio);
        copy_overlap(t.tail, t.b - kWindowBytes, pos, audio);
    }
    if (disc_.usable) {
        const std::int64_t lo = std::max(pos, disc_.a + kWindowBytes);
        const std::int64_t hi = std::min(end, disc_.b - kWindowBytes);
        if (lo < hi) {
            disc_.core.update(audio.subspan(static_cast<std::size_t>(lo - pos), static_cast<std::size_t>(hi - lo)));
        }
        copy_overlap(disc_.head, disc_.a - kWindowBytes, pos, audio);
        copy_overlap(disc_.tail, disc_.b - kWindowBytes, pos, audio);
    }
    if (has_syndromes()) {
        add_words(audio, pos);
    }
    position_ = end;
}

/// Makes each word from two bytes, then adds it to the remainder of its column (rows 1 to K) and
/// keeps it when it is in the first two rows or after row K - 1.
void CtdbAccumulator::add_words(std::span<const std::uint8_t> audio, std::int64_t pos) {
    const auto& table = detail::RsEncodeTable::get();
    std::size_t i = 0;
    std::int64_t word = pos / 2;
    std::uint16_t value = 0;
    const auto put = [&](std::int64_t w, std::uint16_t v) {
        const std::int64_t row = w / kStride;
        const auto column = static_cast<std::size_t>(w % kStride);
        if (row >= 1 && row <= rows_) {
            detail::rs_feed(remainders_[column], v, table);
        }
        if (w < 2 * kStride) {
            head_words_[static_cast<std::size_t>(w)] = v;
        }
        if (w >= tail_first_) {
            tail_words_[static_cast<std::size_t>(w - tail_first_)] = v;
        }
    };
    if (pending_) {
        value = static_cast<std::uint16_t>(*pending_ | (audio[0] << 8U));
        pending_.reset();
        put(word, value);
        ++word;
        i = 1;
    }
    // The fast part: whole rows of the column registers, with no division for each word.
    std::int64_t row = word / kStride;
    auto column = static_cast<std::size_t>(word % kStride);
    for (; i + 1 < audio.size(); i += 2) {
        value = static_cast<std::uint16_t>(audio[i] | (audio[i + 1] << 8U));
        if (row >= 1 && row <= rows_ && word >= 2 * kStride && word < tail_first_) {
            detail::rs_feed(remainders_[column], value, table);
        } else {
            put(word, value);
        }
        ++word;
        if (++column == static_cast<std::size_t>(kStride)) {
            column = 0;
            ++row;
        }
    }
    if (i < audio.size()) {
        pending_ = audio[i];
    }
}

/// Reads the word from the first two rows or from the end.
std::uint16_t CtdbAccumulator::edge_word(std::int64_t index) const {
    if (index < 2 * kStride) {
        return head_words_[static_cast<std::size_t>(index)];
    }
    return tail_words_[static_cast<std::size_t>(index - tail_first_)];
}

/// The column y at shift s holds the words (k + 1) * stride + y + 2s of the rip, k from 0 to K - 1.
/// When y + 2s is outside the row, it is the next or the previous column with one word taken out
/// at one end and one word put in at the other end.
void CtdbAccumulator::column_syndromes(std::int32_t column, std::int32_t shift, int n,
                                       std::span<std::uint16_t> out) const {
    const auto& gf = detail::Gf16::get();
    const std::int64_t c = std::int64_t{column} + 2 * std::int64_t{shift};
    const std::int64_t k = rows_;
    if (c >= 0 && c < kStride) {
        detail::rs_syndromes(remainders_[static_cast<std::size_t>(c)], n, out);
        return;
    }
    if (c >= kStride) {
        const std::int64_t base = c - kStride;
        detail::rs_syndromes(remainders_[static_cast<std::size_t>(base)], n, out);
        const std::uint16_t first = edge_word(kStride + base);
        const std::uint16_t last = edge_word((k + 1) * kStride + base);
        for (int i = 0; i < n; ++i) {
            auto& v = out[static_cast<std::size_t>(i)];
            v = static_cast<std::uint16_t>(v ^ gf.mul_exp(first, detail::gf_mod(std::int64_t{i} * (k - 1))));
            v = static_cast<std::uint16_t>(gf.mul_exp(v, i) ^ last);
        }
        return;
    }
    const std::int64_t base = c + kStride;
    detail::rs_syndromes(remainders_[static_cast<std::size_t>(base)], n, out);
    const std::uint16_t first = edge_word(base);
    const std::uint16_t last = edge_word(k * kStride + base);
    for (int i = 0; i < n; ++i) {
        auto& v = out[static_cast<std::size_t>(i)];
        v = gf.mul_exp(static_cast<std::uint16_t>(v ^ last), detail::gf_mod(-i));
        v = static_cast<std::uint16_t>(v ^ gf.mul_exp(first, detail::gf_mod(std::int64_t{i} * (k - 1))));
    }
}

/// Starts at the shift -window: the head, then the core. Then it moves the window by one byte at a
/// time: the first byte goes out, and the next byte of the tail comes in.
std::vector<std::uint32_t> CtdbAccumulator::all_shifts(const Track& t) const {
    const std::int64_t length = t.b - t.a;  // The bytes of each window.
    const std::int64_t core_bytes = length - 2 * kWindowBytes;
    // The core CRC from Crc32 starts with all ones; take that part out to get the zero-start state.
    const std::uint32_t ones_core = shift_state(0xFFFFFFFFU, static_cast<std::uint64_t>(core_bytes));
    const std::uint32_t core_zero = ~t.core.value() ^ ones_core;
    std::uint32_t head_zero = 0;
    for (const auto b : t.head) {
        head_zero = feed(head_zero, b);
    }
    std::uint32_t state = shift_state(head_zero, static_cast<std::uint64_t>(core_bytes)) ^ core_zero;
    const std::uint32_t out_power = x_pow_bytes(static_cast<std::uint64_t>(length));
    std::array<std::uint32_t, 256> out{};
    for (std::size_t x = 0; x < 256; ++x) {
        out[x] = mul_mod(out_power, kTable[x]);
    }
    // crc = ~(state ^ ones), where ones is the effect of the all-ones start over the window.
    const std::uint32_t finish = ~shift_state(0xFFFFFFFFU, static_cast<std::uint64_t>(length));
    std::vector<std::uint32_t> crcs(static_cast<std::size_t>(2 * ctdb_window_samples + 1));
    crcs[0] = state ^ finish;
    for (std::size_t s = 1; s < crcs.size(); ++s) {
        const std::size_t base = (s - 1) * kSampleBytes;
        for (std::size_t i = 0; i < kSampleBytes; ++i) {
            state = feed(state, t.tail[base + i]) ^ out[t.head[base + i]];
        }
        crcs[s] = state ^ finish;
    }
    return crcs;
}

/// Gives the value at the shift of each usable track.
std::vector<std::uint32_t> CtdbAccumulator::track_crcs(std::int32_t shift) const {
    std::vector<std::uint32_t> out;
    shift = std::clamp(shift, -ctdb_window_samples, ctdb_window_samples);
    for (const auto& t : tracks_) {
        out.push_back(t.usable ? all_shifts(t)[static_cast<std::size_t>(shift + ctdb_window_samples)] : 0);
    }
    return out;
}

/// Sums the confidence of the entries for each checksum of each track, then looks for the checksum
/// of the rip at shift 0, then at each other shift.
std::vector<CtdbTrackMatch> CtdbAccumulator::match(const CtdbData& data) const {
    std::vector<CtdbTrackMatch> out;
    for (std::size_t k = 0; k < tracks_.size(); ++k) {
        const auto& t = tracks_[k];
        CtdbTrackMatch m;
        m.number = t.number;
        std::map<std::uint32_t, int> confidence;
        for (const auto& e : data.entries) {
            if (e.track_crcs.size() == tracks_.size()) {
                confidence[e.track_crcs[k]] += e.confidence;
                m.total += e.confidence;
            }
        }
        if (t.usable) {
            m.checked = true;
            const auto crcs = all_shifts(t);
            m.crc = crcs[static_cast<std::size_t>(ctdb_window_samples)];
            int at_zero = 0;
            int best = 0;
            std::int32_t best_shift = 0;
            for (std::size_t s = 0; s < crcs.size(); ++s) {
                const auto it = confidence.find(crcs[s]);
                if (it == confidence.end()) {
                    continue;
                }
                const auto shift = static_cast<std::int32_t>(s) - ctdb_window_samples;
                if (shift == 0) {
                    at_zero = it->second;
                } else if (it->second > best || (it->second == best && std::abs(shift) < std::abs(best_shift))) {
                    best = it->second;
                    best_shift = shift;
                }
            }
            m.confidence = at_zero > 0 ? at_zero : best;
            m.shift = at_zero > 0 ? 0 : best_shift;
        }
        out.push_back(m);
    }
    return out;
}

/// Gives the checksum of the disc range at the shift.
std::uint32_t CtdbAccumulator::disc_crc(std::int32_t shift) const {
    if (!disc_.usable) {
        return 0;
    }
    shift = std::clamp(shift, -ctdb_window_samples, ctdb_window_samples);
    return all_shifts(disc_)[static_cast<std::size_t>(shift + ctdb_window_samples)];
}

/// Writes syndrome i of column y at byte 2 * (i * columns + y).
std::vector<std::uint8_t> CtdbAccumulator::syndrome_bytes(int npar, std::int32_t columns, std::int32_t shift) const {
    if (!has_syndromes() || npar < 1 || npar > ctdb_max_parity || columns < 1 || columns > ctdb_stride_words ||
        std::abs(shift) > kMaxRepairShift) {
        return {};
    }
    const auto cols = static_cast<std::size_t>(columns);
    std::vector<std::uint8_t> out(2 * cols * static_cast<std::size_t>(npar));
    std::array<std::uint16_t, ctdb_max_parity> syn{};
    for (std::size_t y = 0; y < cols; ++y) {
        column_syndromes(static_cast<std::int32_t>(y), shift, npar, syn);
        for (std::size_t i = 0; i < static_cast<std::size_t>(npar); ++i) {
            out[2 * (i * cols + y)] = static_cast<std::uint8_t>(syn[i] & 0xFFU);
            out[2 * (i * cols + y) + 1] = static_cast<std::uint8_t>(syn[i] >> 8U);
        }
    }
    return out;
}

/// Compares the TOC and the row size of the entry with the rip.
Result<void> CtdbAccumulator::check_entry(const CtdbEntry& entry) const {
    if (!has_syndromes()) {
        return fail(ErrorCode::invalid_argument, "The CTDB accumulator does not calculate the syndromes");
    }
    if (entry.syndrome.empty()) {
        return fail(ErrorCode::unsupported, "The CTDB entry has no syndromes");
    }
    if (entry.stride != 0 && entry.stride != ctdb_window_samples) {
        return fail(ErrorCode::unsupported, "The CTDB entry has a different row size");
    }
    if (entry.toc != toc_text_) {
        return fail(ErrorCode::unsupported, "The CTDB entry is for a different TOC");
    }
    return {};
}

/// Calculates the error count of the first column at each shift once, then looks for the smallest
/// count, with the smallest shift first.
Result<CtdbCheck> CtdbAccumulator::check(const CtdbEntry& entry) const {
    if (auto ok = check_entry(entry); !ok) {
        return ok.error();
    }
    const int n = static_cast<int>(entry.syndrome.size());
    const auto un = static_cast<std::size_t>(n);
    std::vector<std::int32_t> order;
    order.push_back(0);
    for (std::int32_t s = 1; s <= kMaxRepairShift; ++s) {
        order.push_back(-s);
        order.push_back(s);
    }
    std::vector<int> counts(order.size());
    std::vector<std::array<std::uint16_t, ctdb_max_parity>> errors(order.size());
    for (std::size_t j = 0; j < order.size(); ++j) {
        auto& e = errors[j];
        column_syndromes(0, order[j], n, e);
        bool zero = true;
        for (std::size_t i = 0; i < un; ++i) {
            e[i] = static_cast<std::uint16_t>(e[i] ^ entry.syndrome[i]);
            zero = zero && e[i] == 0;
        }
        counts[j] = zero ? 0 : detail::rs_error_count(std::span<const std::uint16_t>(e.data(), un));
    }
    CtdbCheck out;
    for (int allowed = 0; allowed < (n + 1) / 2; ++allowed) {
        for (std::size_t j = 0; j < order.size(); ++j) {
            if (counts[j] != allowed) {
                continue;
            }
            if (allowed > 0 &&
                !detail::rs_find_errors(std::span<const std::uint16_t>(errors[j].data(), un), static_cast<int>(rows_))
                     .ok) {
                continue;
            }
            out.found = true;
            out.shift = order[j];
            out.first_column_errors = allowed;
            out.has_errors = allowed != 0 || disc_crc(out.shift) != entry.crc32;
            return out;
        }
    }
    return out;
}

/// Decodes each column, then adds the effect of the fixes to the checksum to check the result.
Result<CtdbRepair> CtdbAccumulator::repair(const CtdbEntry& entry, std::int32_t shift,
                                           std::span<const std::uint8_t> parity) const {
    if (auto ok = check_entry(entry); !ok) {
        return ok.error();
    }
    const auto row_bytes = static_cast<std::size_t>(2 * kStride);
    if (std::abs(shift) > kMaxRepairShift) {
        return fail(ErrorCode::invalid_argument, "The CTDB repair shift is too large");
    }
    if (parity.empty() || parity.size() % row_bytes != 0 || parity.size() / row_bytes > ctdb_max_parity) {
        return fail(ErrorCode::invalid_argument, "The CTDB repair data is not a whole number of rows");
    }
    const int n = static_cast<int>(parity.size() / row_bytes);
    const auto un = static_cast<std::size_t>(n);
    const auto db_word = [&](std::size_t i, std::size_t y) {
        const std::size_t at = 2 * (i * static_cast<std::size_t>(kStride) + y);
        return static_cast<std::uint16_t>(parity[at] | (parity[at + 1] << 8U));
    };
    for (std::size_t i = 0; i < std::min(un, entry.syndrome.size()); ++i) {
        if (db_word(i, 0) != entry.syndrome[i]) {
            return fail(ErrorCode::conflict, "The CTDB repair data is not the data of the entry");
        }
    }
    CtdbRepair out;
    out.npar = n;
    out.shift = shift;
    out.can_recover = true;
    std::array<std::uint16_t, ctdb_max_parity> e{};
    for (std::size_t y = 0; y < static_cast<std::size_t>(kStride); ++y) {
        column_syndromes(static_cast<std::int32_t>(y), shift, n, e);
        bool zero = true;
        for (std::size_t i = 0; i < un; ++i) {
            e[i] = static_cast<std::uint16_t>(e[i] ^ db_word(i, y));
            zero = zero && e[i] == 0;
        }
        if (zero) {
            continue;
        }
        const auto found =
            detail::rs_find_errors(std::span<const std::uint16_t>(e.data(), un), static_cast<int>(rows_));
        if (!found.ok) {
            out.can_recover = false;
            out.fixes.clear();
            return out;
        }
        for (std::size_t j = 0; j < found.positions.size(); ++j) {
            const std::int64_t k = rows_ - 1 - found.positions[j];
            const std::int64_t word = (k + 1) * kStride + static_cast<std::int64_t>(y) + 2 * std::int64_t{shift};
            out.fixes.push_back({2 * word, found.values[j]});
        }
    }
    std::sort(out.fixes.begin(), out.fixes.end(), [](const CtdbFix& a, const CtdbFix& b) { return a.byte < b.byte; });
    std::uint32_t crc = disc_crc(shift);
    const std::int64_t end = disc_.b + std::int64_t{shift} * kSampleBytes;
    for (const auto& f : out.fixes) {
        crc ^= word_crc(f.value, static_cast<std::uint64_t>(end - f.byte - 2));
    }
    out.crc_ok = crc == entry.crc32;
    return out;
}

/// Builds the fields in the order of the CUETools client.
Result<CtdbSubmission> CtdbAccumulator::submission(const CtdbData& lookup, const CtdbSubmitInfo& info) const {
    if (!has_syndromes()) {
        return fail(ErrorCode::invalid_argument, "The CTDB accumulator does not calculate the syndromes");
    }
    if (info.npar < 1 || info.npar > ctdb_max_parity || std::abs(info.shift) > kMaxRepairShift) {
        return fail(ErrorCode::invalid_argument, "The CTDB submission has a bad npar or shift");
    }
    if (!disc_.usable || std::any_of(tracks_.begin(), tracks_.end(), [](const Track& t) { return !t.usable; })) {
        return fail(ErrorCode::unsupported, "A track is too short for its CTDB checksum");
    }
    CtdbSubmission out;
    auto& f = out.fields;
    if (info.parity_file) {
        out.parity_file = syndrome_bytes(info.npar, ctdb_stride_words, info.shift);
        f.emplace_back("parityfile", "1");
    }
    std::array<std::uint16_t, ctdb_max_parity> syn{};
    column_syndromes(0, info.shift, 8, syn);
    const auto parity = detail::rs_parity(std::span<const std::uint16_t>(syn.data(), 8));
    std::vector<std::uint8_t> parity_bytes;
    for (const auto v : parity) {
        parity_bytes.push_back(static_cast<std::uint8_t>(v & 0xFFU));
        parity_bytes.push_back(static_cast<std::uint8_t>(v >> 8U));
    }
    f.emplace_back("parity", to_base64(parity_bytes));
    f.emplace_back("syndrome", to_base64(syndrome_bytes(info.npar, 1, info.shift)));
    if (info.confirm_id != 0) {
        f.emplace_back("confirmid", std::to_string(info.confirm_id));
    }
    std::int64_t max_id = 0;
    for (const auto& e : lookup.entries) {
        max_id = std::max(max_id, e.id);
    }
    f.emplace_back("ctdb", "2");
    f.emplace_back("npar", std::to_string(info.npar));
    f.emplace_back("maxid", std::to_string(max_id));
    f.emplace_back("toc", toc_text_);
    f.emplace_back("crc32", std::to_string(static_cast<std::int32_t>(disc_crc(info.shift))));
    std::string crcs;
    for (const auto c : track_crcs(info.shift)) {
        std::array<char, 9> hex{};
        (void)std::snprintf(hex.data(), hex.size(), "%08x", c);
        crcs += crcs.empty() ? "" : " ";
        crcs += hex.data();
    }
    f.emplace_back("trackcrcs", crcs);
    f.emplace_back("confidence", std::to_string(info.confidence));
    f.emplace_back("userid", info.user_id);
    f.emplace_back("quality", std::to_string(info.quality));
    const std::pair<const char*, const std::string*> optional_fields[] = {
        {"drivename", &info.drive_name}, {"barcode", &info.barcode}, {"artist", &info.artist}, {"title", &info.title}};
    for (const auto& [name, value] : optional_fields) {
        if (!value->empty()) {
            f.emplace_back(name, *value);
        }
    }
    return out;
}

/// Copies the fields, sets npar, takes the first word of each row as the syndromes of the first
/// column, and keeps the first rows of the repair data when it is sent.
Result<CtdbSubmission> ctdb_reduce_submission(const CtdbSubmission& full, int npar, bool parity_file) {
    const auto row_bytes = static_cast<std::size_t>(2 * kStride);
    const auto rows = full.parity_file.size() / row_bytes;
    if (full.parity_file.empty() || full.parity_file.size() % row_bytes != 0) {
        return fail(ErrorCode::invalid_argument, "The CTDB submission has no repair data");
    }
    if (npar < 1 || static_cast<std::size_t>(npar) > rows) {
        return fail(ErrorCode::invalid_argument, "The CTDB submission does not have the rows of npar");
    }
    std::vector<std::uint8_t> syndrome;
    for (std::size_t r = 0; r < static_cast<std::size_t>(npar); ++r) {
        syndrome.push_back(full.parity_file[r * row_bytes]);
        syndrome.push_back(full.parity_file[r * row_bytes + 1]);
    }
    CtdbSubmission out;
    if (parity_file) {
        out.fields.emplace_back("parityfile", "1");
        out.parity_file.assign(
            full.parity_file.begin(),
            full.parity_file.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(npar) * row_bytes));
    }
    for (const auto& [name, value] : full.fields) {
        if (name == "parityfile") {
            continue;
        }
        if (name == "syndrome") {
            out.fields.emplace_back(name, to_base64(syndrome));
        } else if (name == "npar") {
            out.fields.emplace_back(name, std::to_string(npar));
        } else {
            out.fields.emplace_back(name, value);
        }
    }
    return out;
}

/// Gives 2 bytes for each of the 11760 columns of each row.
std::int64_t ctdb_parity_bytes(int npar) noexcept {
    return std::int64_t{std::clamp(npar, 1, ctdb_max_parity)} * 2 * kStride;
}

/// Gives the submission address.
std::string ctdb_submit_url() {
    return kSubmitUrl;
}

/// Writes one part for each field, then the repair data as the file data.bin.
std::vector<std::uint8_t> ctdb_submit_body(const CtdbSubmission& submission, std::string_view boundary) {
    std::string text;
    const auto add = [&text](std::string_view part) { text.append(part.data(), part.size()); };
    for (const auto& [name, value] : submission.fields) {
        add("--");
        add(boundary);
        add("\r\nContent-Disposition: form-data; name=\"");
        add(name);
        add("\"\r\n\r\n");
        add(value);
        add("\r\n");
    }
    std::vector<std::uint8_t> out(text.begin(), text.end());
    if (!submission.parity_file.empty()) {
        std::string head = "--";
        head.append(boundary.data(), boundary.size());
        head +=
            "\r\nContent-Disposition: form-data; name=\"parityfile\"; filename=\"data.bin\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n";
        out.insert(out.end(), head.begin(), head.end());
        out.insert(out.end(), submission.parity_file.begin(), submission.parity_file.end());
        out.push_back('\r');
        out.push_back('\n');
    }
    std::string foot = "--";
    foot.append(boundary.data(), boundary.size());
    foot += "--\r\n";
    out.insert(out.end(), foot.begin(), foot.end());
    return out;
}

/// Reads the attributes of the root element ctdb.
Result<CtdbSubmitResult> parse_ctdb_submit_response(std::string_view xml) {
    const auto at = xml.find("<ctdb");
    if (at == std::string_view::npos) {
        return fail(ErrorCode::parse, "The CTDB answer is not CTDB XML");
    }
    const auto end = xml.find('>', at);
    if (end == std::string_view::npos) {
        return fail(ErrorCode::parse, "The CTDB answer has a root element that does not end");
    }
    const auto tag = xml.substr(at, end - at);
    CtdbSubmitResult out;
    out.status = attribute(tag, "status");
    out.message = attribute(tag, "message");
    out.npar = static_cast<int>(decimal(attribute(tag, "npar")));
    return out;
}

/// Divides the byte of each fix by the bytes of a sector.
std::vector<std::int32_t> CtdbRepair::sectors() const {
    std::vector<std::int32_t> out;
    for (const auto& f : fixes) {
        for (const std::int64_t b : {f.byte, f.byte + 1}) {
            const auto s = static_cast<std::int32_t>(b / 2352);
            if (out.empty() || out.back() != s) {
                out.push_back(s);
            }
        }
    }
    return out;
}

/// Adds the value of each fix in the range to its two bytes.
void CtdbRepair::apply(std::span<std::uint8_t> audio, std::int64_t first_byte) const {
    const std::int64_t last = first_byte + static_cast<std::int64_t>(audio.size());
    auto it = std::lower_bound(fixes.begin(), fixes.end(), first_byte - 1,
                               [](const CtdbFix& f, std::int64_t b) { return f.byte < b; });
    for (; it != fixes.end() && it->byte < last; ++it) {
        const std::uint8_t bytes[2] = {static_cast<std::uint8_t>(it->value & 0xFFU),
                                       static_cast<std::uint8_t>(it->value >> 8U)};
        for (std::int64_t i = 0; i < 2; ++i) {
            const std::int64_t b = it->byte + i;
            if (b >= first_byte && b < last) {
                audio[static_cast<std::size_t>(b - first_byte)] ^= bytes[i];
            }
        }
    }
}

}  // namespace dc::cd

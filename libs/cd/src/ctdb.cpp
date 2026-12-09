// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/cd/ctdb.hpp"

#include <algorithm>
#include <array>
#include <charconv>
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
        e.has_parity = !attribute(tag, "hasparity").empty();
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

/// Finds the byte range of the checksum of each audio track of the first session.
CtdbAccumulator::CtdbAccumulator(const Toc& toc) {
    const auto audio = toc.audio_tracks();
    if (audio.empty()) {
        return;
    }
    const std::int32_t first = toc.tracks[audio.front()].lba;
    const std::int64_t samples = std::int64_t{toc.audio_leadout() - first} * 588;
    total_bytes_ = samples * kSampleBytes;
    const std::int64_t r = samples % ctdb_window_samples;
    for (std::size_t k = 0; k < audio.size(); ++k) {
        Track t;
        t.number = toc.tracks[audio[k]].number;
        const std::int64_t start = std::int64_t{toc.tracks[audio[k]].lba - first} * 588;
        const std::int64_t end = k + 1 < audio.size() ? std::int64_t{toc.tracks[audio[k + 1]].lba - first} * 588
                                                      : samples - ctdb_window_samples - r;
        t.a = (k == 0 ? ctdb_window_samples : start) * kSampleBytes;
        t.b = end * kSampleBytes;
        t.usable = t.b - t.a >= 2 * kWindowBytes;
        if (t.usable) {
            t.head.assign(static_cast<std::size_t>(2 * kWindowBytes), 0);
            t.tail.assign(static_cast<std::size_t>(2 * kWindowBytes), 0);
        }
        tracks_.push_back(std::move(t));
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
    position_ = end;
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

}  // namespace dc::cd

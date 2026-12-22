// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/program_stream.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cstring>

namespace dc::dvd {

/// Writes the start code 00 00 01 BA, the SCR with its marker bits, the mux rate and a stuffing length of 0.
void put_pack_header(u8* p, s64 scr, u32 mux_rate) noexcept {
    const u64 v = static_cast<u64>(scr) & 0x1ffffffffULL;
    p[0] = 0x00;
    p[1] = 0x00;
    p[2] = 0x01;
    p[3] = 0xba;
    p[4] = static_cast<u8>(0x44 | ((v >> 27) & 0x38) | ((v >> 28) & 0x03));
    p[5] = static_cast<u8>(v >> 20);
    p[6] = static_cast<u8>(((v >> 12) & 0xf8) | 0x04 | ((v >> 13) & 0x03));
    p[7] = static_cast<u8>(v >> 5);
    p[8] = static_cast<u8>(((v << 3) & 0xf8) | 0x04);
    p[9] = 0x01;
    p[10] = static_cast<u8>(mux_rate >> 14);
    p[11] = static_cast<u8>(mux_rate >> 6);
    p[12] = static_cast<u8>(((mux_rate << 2) & 0xfc) | 0x03);
    p[13] = 0xf8;
}

/// Takes the pack header, the system header, the PES header with its PTS and extension, and the sub-stream header
/// from the pack size.
usize first_private_pack_room(const PrivatePackOptions& options) noexcept {
    return kPackBytes - kPackHeaderBytes - options.system_header.size() - 9 - (options.pts ? 5 : 0) -
           (options.pstd_buffer ? 3 : 0) - options.substream_header.size();
}

/// Fills one pack after another until the payload is used, then pads the last pack.
std::vector<Pack> private_stream_packs(std::span<const u8> payload, const PrivatePackOptions& options) {
    const auto& sub = options.substream_header;
    std::vector<Pack> packs;
    usize done = 0;
    while (done < payload.size() || packs.empty()) {
        Pack pack{};
        put_pack_header(pack.data(), options.scr, options.mux_rate);
        const bool first = packs.empty();
        const bool pts = first && options.pts.has_value();
        const bool pstd = first && options.pstd_buffer.has_value();
        const usize system = first ? options.system_header.size() : 0;
        std::memcpy(pack.data() + kPackHeaderBytes, options.system_header.data(), system);
        // 00 00 01 BD, the length, the flags, the header length, the PTS, the extension flags and the P-STD field.
        const usize header = usize{9} + (pts ? 5U : 0U) + (pstd ? 3U : 0U);
        const usize room = kPackBytes - kPackHeaderBytes - system - header - sub.size();
        const usize take = std::min(room, payload.size() - done);
        usize left = room - take;
        const usize stuffing = left < 6 ? left : 0;
        left -= stuffing;
        u8* p = pack.data() + kPackHeaderBytes + system;
        p[0] = 0x00;
        p[1] = 0x00;
        p[2] = 0x01;
        p[3] = kPrivateStream1;
        detail::put16(p + 4, static_cast<u32>(header - 6 + stuffing + sub.size() + take));
        p[6] = 0x81;
        p[7] = static_cast<u8>((pts ? 0x80 : 0x00) | (pstd ? 0x01 : 0x00));
        p[8] = static_cast<u8>((pts ? 5U : 0U) + (pstd ? 3U : 0U) + stuffing);
        usize at = 9;
        if (pts) {
            detail::put_pts(p + at, *options.pts);
            at += 5;
        }
        if (pstd) {
            // The extension flags: only the P-STD buffer flag, with the reserved bits set. Then '01', the scale 1
            // (units of 1024 bytes) and the 13-bit size.
            p[at] = 0x1e;
            p[at + 1] = static_cast<u8>(0x60 | ((*options.pstd_buffer >> 8) & 0x1f));
            p[at + 2] = static_cast<u8>(*options.pstd_buffer);
            at += 3;
        }
        std::memset(p + at, 0xff, stuffing);
        at += stuffing;
        std::memcpy(p + at, sub.data(), sub.size());
        at += sub.size();
        if (take > 0) {
            std::memcpy(p + at, payload.data() + done, take);
        }
        at += take;
        done += take;
        if (left > 0) {
            p[at] = 0x00;
            p[at + 1] = 0x00;
            p[at + 2] = 0x01;
            p[at + 3] = kPaddingStream;
            detail::put16(p + at + 4, static_cast<u32>(left - 6));
            std::memset(p + at + 6, 0xff, left - 6);
        }
        packs.push_back(pack);
    }
    return packs;
}

}  // namespace dc::dvd

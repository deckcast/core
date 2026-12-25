// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/splice.hpp>

#include <deckcast/base/byte_order.hpp>

namespace dc::broadcast {

namespace {

using endian::append_be;
using endian::get_be;

constexpr u8 table_id = 0xFC;
constexpr u8 splice_insert_type = 5;
constexpr usize header_size = 14;  ///< The bytes before the command.
constexpr u64 pts_mask = 0x1'FFFF'FFFFU;

/// Calculates the CRC-32 of MPEG-2 sections: polynomial 04C11DB7h, start FFFFFFFFh, no reflection. A section has
/// only some bytes, so a table is not necessary.
u32 section_crc(std::span<const u8> data) {
    u32 crc = 0xFFFF'FFFFU;
    for (const u8 byte : data) {
        crc ^= static_cast<u32>(byte) << 24U;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000'0000U) != 0 ? (crc << 1U) ^ 0x04C1'1DB7U : crc << 1U;
        }
    }
    return crc;
}

/// Adds a 33-bit time with the flags in the 7 bits before it.
void append_time(std::vector<u8>& out, u8 flags, u64 value) {
    append_be(out, (static_cast<u64>(flags) << 32U) | (value & pts_mask), 5);
}

/// Reads the values of a command in their order. A read after the end gives 0 and sets failed().
class Reader {
public:
    /// Reads the data from its start.
    explicit Reader(std::span<const u8> data) : data_(data) {}

    /// Gives the next bytes as one number, the highest byte first.
    u64 take(usize count) {
        if (failed_ || data_.size() - at_ < count) {
            failed_ = true;
            return 0;
        }
        const u64 value = get_be(data_.data() + at_, count);
        at_ += count;
        return value;
    }

    /// Tells if the data was too short.
    [[nodiscard]] bool failed() const noexcept { return failed_; }

private:
    std::span<const u8> data_;
    usize at_{0};
    bool failed_{false};
};

}  // namespace

/// An item that starts later than the end of the advert before it starts a new break.
std::vector<AdBreak> find_breaks(std::span<const RundownItem> items) {
    std::vector<AdBreak> breaks;
    bool open = false;
    for (const RundownItem& item : items) {
        if (item.secondary()) {
            continue;
        }
        if (item.kind != ItemKind::advert) {
            open = false;
            continue;
        }
        if (!open || item.starts_ms > breaks.back().ends_ms) {
            breaks.push_back({item.starts_ms, item.ends_ms, 0});
        }
        breaks.back().ends_ms = item.ends_ms;
        ++breaks.back().adverts;
        open = true;
    }
    return breaks;
}

/// The reserved bits are 1, as the standard requires.
std::vector<u8> encode_splice(const SpliceInsert& s) {
    std::vector<u8> command;
    append_be(command, s.event_id, 4);
    command.push_back(s.cancel ? 0xFF : 0x7F);
    if (!s.cancel) {
        // out_of_network, program_splice, duration, immediate, and 4 reserved bits.
        command.push_back(static_cast<u8>((s.out_of_network ? 0x80U : 0U) | 0x40U | (s.length ? 0x20U : 0U) |
                                          (s.pts ? 0U : 0x10U) | 0x0FU));
        if (s.pts) {
            append_time(command, 0xFE, *s.pts);  // time_specified and 6 reserved bits.
        }
        if (s.length) {
            append_time(command, s.auto_return ? 0xFE : 0x7E, *s.length);
        }
        append_be(command, s.program_id, 2);
        command.push_back(s.avail);
        command.push_back(s.avails);
    }

    std::vector<u8> out{table_id};
    // The length counts the bytes after it: the rest of the header, the command, the descriptor length and the CRC.
    const usize length = header_size - 3 + command.size() + 2 + 4;
    append_be(out, 0x3000U | length, 2);            // No private section, SAP type not specified.
    out.push_back(0);                               // The protocol version.
    append_be(out, 0, 5);                           // Not encrypted, no pts_adjustment.
    out.push_back(0);                               // cw_index.
    append_be(out, 0xFFF000U | command.size(), 3);  // No tier, and the length of the command.
    out.push_back(splice_insert_type);
    out.insert(out.end(), command.begin(), command.end());
    append_be(out, 0, 2);  // No descriptors.
    append_be(out, section_crc(out), 4);
    return out;
}

/// The CRC of a full section, with its CRC bytes, is 0.
Result<SpliceInsert> decode_splice(std::span<const u8> section) {
    const auto bad = [] { return fail(ErrorCode::parse, "The splice message is not correct."); };
    if (section.size() < header_size + 6 || section[0] != table_id) {
        return bad();
    }
    const usize size = (get_be(section.data() + 1, 2) & 0xFFFU) + 3;
    if (size < header_size + 6 || size > section.size()) {
        return bad();
    }
    section = section.first(size);
    if (section_crc(section) != 0) {
        return fail(ErrorCode::parse, "The checksum of the splice message is not correct.");
    }
    if ((section[4] & 0x80U) != 0) {
        return fail(ErrorCode::unsupported, "The splice message is encrypted.");
    }
    if (section[13] != splice_insert_type) {
        return fail(ErrorCode::unsupported, "The splice message has a different command.");
    }
    const u64 adjustment = get_be(section.data() + 4, 5) & pts_mask;

    // An old encoder can give the command length FFFh, so the reader uses the length of the section.
    Reader reader(section.subspan(header_size, size - header_size - 6));
    SpliceInsert s;
    s.event_id = static_cast<u32>(reader.take(4));
    s.cancel = (reader.take(1) & 0x80U) != 0;
    if (!s.cancel) {
        const u64 flags = reader.take(1);
        s.out_of_network = (flags & 0x80U) != 0;
        if (!reader.failed() && (flags & 0x40U) == 0) {
            return fail(ErrorCode::unsupported, "The splice message is for single components.");
        }
        if ((flags & 0x10U) == 0) {
            // Without the first bit, the time is not specified and has only this byte.
            const u64 first = reader.take(1);
            if ((first & 0x80U) != 0) {
                s.pts = ((((first & 1U) << 32U) | reader.take(4)) + adjustment) & pts_mask;
            }
        }
        if ((flags & 0x20U) != 0) {
            const u64 value = reader.take(5);
            s.auto_return = (value >> 39U) != 0;
            s.length = value & pts_mask;
        }
        s.program_id = static_cast<u16>(reader.take(2));
        s.avail = static_cast<u8>(reader.take(1));
        s.avails = static_cast<u8>(reader.take(1));
    }
    if (reader.failed()) {
        return bad();
    }
    return s;
}

}  // namespace dc::broadcast

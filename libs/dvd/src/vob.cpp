// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/vob.hpp>

#include "bytes.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace dc::dvd {
namespace {

/// The spans of the forward search pointers, in 0.5 s steps (120 s down to 0.5 s).
constexpr std::array<s64, 19> kSpansHalfSeconds{240, 120, 60, 20, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};

/// Reads the packs of a stream one at a time and collects the VOBUs.
class StreamScanner {
public:
    /// Keeps the frame time for the end of the last VOBU.
    explicit StreamScanner(s64 frame_ticks) : frame_ticks_(frame_ticks) {}

    /// Reads one 2048-byte pack. Fails when it is not a pack.
    Result<void> add(const u8* p) {
        if (p[0] != 0 || p[1] != 0 || p[2] != 1 || p[3] != 0xba || (p[4] & 0xc0) != 0x40) {
            return fail(ErrorCode::parse, "Sector " + std::to_string(sector_) + " is not an MPEG-2 pack");
        }
        const s64 scr = detail::get_scr(p + 4);
        if (sector_ == 0) {
            stream_.mux_rate = (static_cast<u32>(p[10]) << 14) | (static_cast<u32>(p[11]) << 6) | (p[12] >> 2);
        }
        usize at = 14 + (p[13] & 7U);
        while (at + 6 <= kSectorSize) {
            if (p[at] != 0 || p[at + 1] != 0 || p[at + 2] != 1) {
                break;
            }
            const u8 id = p[at + 3];
            const usize length = detail::get16(p + at + 4);
            const usize end = std::min(kSectorSize, at + 6 + length);
            if (id == 0xbf && at + 6 < kSectorSize && p[at + 6] == 0x00) {
                start_unit(scr);
            } else if (id >= 0xe0 && id <= 0xef) {
                video(p, at, end);
            } else if (id == 0xbd && at + 8 < kSectorSize) {
                const usize payload = at + 9 + p[at + 8];
                if (payload < end) {
                    const u8 sub = p[payload];
                    if (sub >= 0x80 && sub <= 0x87) {
                        mark(current_audio_);
                    } else if (sub >= 0x20 && sub <= 0x3f) {
                        mark(current_subpicture_);
                    }
                }
            } else if (id >= 0xc0 && id <= 0xdf) {
                mark(current_audio_);
            }
            at = end;
        }
        ++sector_;
        return {};
    }

    /// Closes the last VOBU and gives the stream.
    Result<ProgramStream> finish() {
        if (stream_.units.empty()) {
            return fail(ErrorCode::parse, "The stream has no NAV packs (it is not a DVD-Video stream)");
        }
        close_unit();
        stream_.sectors = sector_;
        for (usize i = 0; i < stream_.units.size(); ++i) {
            auto& u = stream_.units[i];
            u.end_pts = i + 1 < stream_.units.size() ? stream_.units[i + 1].start_pts : max_pts_ + frame_ticks_;
        }
        stream_.first_pts = stream_.units.front().start_pts;
        stream_.end_pts = stream_.units.back().end_pts;
        return std::move(stream_);
    }

private:
    /// Starts a VOBU at this sector.
    void start_unit(s64 scr) {
        close_unit();
        VobUnit u;
        u.first_sector = sector_;
        u.scr = scr;
        u.start_pts = -1;
        stream_.units.push_back(u);
        current_audio_ = false;
        current_subpicture_ = false;
        references_ = 0;
        open_reference_ = false;
    }

    /// Sets the size of the VOBU that ends here, and the end of a reference picture that is still open.
    void close_unit() {
        if (stream_.units.empty()) {
            return;
        }
        auto& u = stream_.units.back();
        u.sectors = sector_ - u.first_sector;
        if (open_reference_ && references_ > 0 && references_ <= 3) {
            u.reference_end[references_ - 1] = u.sectors - 1;
        }
        open_reference_ = false;
        if (u.start_pts < 0) {
            u.start_pts = stream_.units.size() > 1 ? stream_.units[stream_.units.size() - 2].start_pts : 0;
        }
    }

    /// Records the first pack of a kind in the VOBU.
    void mark(bool& seen) {
        if (stream_.units.empty() || seen) {
            return;
        }
        seen = true;
        auto& u = stream_.units.back();
        const u32 rel = sector_ - u.first_sector;
        if (&seen == &current_audio_) {
            u.first_audio = rel;
        } else {
            u.first_subpicture = rel;
        }
    }

    /// Reads the PTS of a video packet and finds the picture start codes in its data.
    void video(const u8* p, usize at, usize end) {
        if (at + 9 > end) {
            return;
        }
        const u8 flags = p[at + 7];
        const usize payload = at + 9 + p[at + 8];
        if ((flags & 0x80) != 0 && at + 14 <= end && !stream_.units.empty()) {
            const s64 pts = detail::get_pts(p + at + 9);
            auto& u = stream_.units.back();
            if (u.start_pts < 0 || pts < u.start_pts) {
                u.start_pts = pts;
            }
            max_pts_ = std::max(max_pts_, pts);
        }
        for (usize i = payload; i < end; ++i) {
            window_ = (window_ << 8) | p[i];
            if (pending_type_ > 0) {
                if (--pending_type_ == 0) {
                    picture((p[i] >> 3) & 7U);
                }
                continue;
            }
            if ((window_ & 0xffffffffU) == 0x00000100U) {
                pending_type_ = 2;  // The type is in the second byte after the start code.
            }
        }
    }

    /// Ends the open reference picture here and opens a new one for I and P pictures.
    void picture(u32 type) {
        if (stream_.units.empty()) {
            return;
        }
        auto& u = stream_.units.back();
        const u32 rel = sector_ - u.first_sector;
        if (open_reference_ && references_ > 0 && references_ <= 3) {
            u.reference_end[references_ - 1] = rel;
        }
        open_reference_ = false;
        if ((type == 1 || type == 2) && references_ < 3) {
            ++references_;
            open_reference_ = true;
        }
    }

    s64 frame_ticks_;
    ProgramStream stream_;
    u32 sector_{0};
    s64 max_pts_{0};
    bool current_audio_{false};
    bool current_subpicture_{false};
    u32 references_{0};
    bool open_reference_{false};
    u64 window_{0xffffffff};
    int pending_type_{0};
};

/// Writes the four nibbles of a colour or contrast pair: codes 3 and 2, then 1 and 0.
void put_nibbles(u8* p, const std::array<u8, 4>& v) {
    p[0] = static_cast<u8>((v[3] << 4) | (v[2] & 0x0f));
    p[1] = static_cast<u8>((v[1] << 4) | (v[0] & 0x0f));
}

/// Writes the highlight general information, the colour groups and the button table of the PCI.
void put_highlight(u8* pack, const Highlight& h) {
    detail::put16(pack + 0x8d, 0x0001);  // All new highlight information.
    detail::put32(pack + 0x8f, static_cast<u32>(h.start_pts));
    detail::put32(pack + 0x93, static_cast<u32>(h.end_pts));
    detail::put32(pack + 0x97, static_cast<u32>(h.end_pts));
    detail::put16(pack + 0x9b, 0x1000);  // One button group of the normal type.
    const auto n = static_cast<u8>(std::min<usize>(h.buttons.size(), 36));
    pack[0x9d] = 1;
    pack[0x9e] = n;
    pack[0x9f] = n;
    pack[0xa1] = h.force_select;
    for (usize g = 0; g < 3; ++g) {
        u8* c = pack + 0xa3 + 8 * g;
        put_nibbles(c, h.groups[g].selected_color);
        put_nibbles(c + 2, h.groups[g].selected_contrast);
        put_nibbles(c + 4, h.groups[g].action_color);
        put_nibbles(c + 6, h.groups[g].action_contrast);
    }
    for (usize i = 0; i < n; ++i) {
        const auto& b = h.buttons[i];
        u8* e = pack + 0xbb + 18 * i;
        e[0] = static_cast<u8>(((b.color_set & 3U) << 6) | ((b.left >> 4) & 0x3f));
        e[1] = static_cast<u8>(((b.left & 0x0f) << 4) | ((b.right >> 8) & 0x03));
        e[2] = static_cast<u8>(b.right & 0xff);
        e[3] = static_cast<u8>((b.top >> 4) & 0x3f);
        e[4] = static_cast<u8>(((b.top & 0x0f) << 4) | ((b.bottom >> 8) & 0x03));
        e[5] = static_cast<u8>(b.bottom & 0xff);
        for (usize k = 0; k < 4; ++k) {
            e[6 + k] = static_cast<u8>(b.neighbours[k] & 0x3f);
        }
        std::memcpy(e + 10, b.command.bytes.data(), 8);
    }
}

/// Reads the four nibbles that put_nibbles() writes: codes 3 and 2 in the first byte, codes 1 and 0 in the second.
std::array<u8, 4> get_nibbles(const u8* p) noexcept {
    return {static_cast<u8>(p[1] & 0x0f), static_cast<u8>(p[1] >> 4), static_cast<u8>(p[0] & 0x0f),
            static_cast<u8>(p[0] >> 4)};
}

/// Tells if a pack of 2048 bytes is a NAV pack: a PCI packet at 0x26 and a DSI packet at 0x400.
bool is_nav_pack(const u8* pack) noexcept {
    const u8 pci_head[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xd4, 0x00};
    const u8 dsi_head[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xfa, 0x01};
    return std::memcmp(pack, "\x00\x00\x01\xba", 4) == 0 && std::memcmp(pack + 0x26, pci_head, sizeof pci_head) == 0 &&
           std::memcmp(pack + 0x400, dsi_head, sizeof dsi_head) == 0;
}

}  // namespace

/// Reads the highlight general information, the colour groups and the button entries of the first group.
std::optional<Highlight> read_highlight(const u8* pack) {
    if (!is_nav_pack(pack) || (detail::get16(pack + 0x8d) & 0x03) == 0) {
        return std::nullopt;
    }
    Highlight h;
    h.start_pts = detail::get32(pack + 0x8f);
    h.end_pts = detail::get32(pack + 0x93);
    const u32 groups = std::max<u32>(1, (detail::get16(pack + 0x9b) >> 12) & 0x03);
    const usize slots = 36 / groups;
    const usize count = std::min<usize>(pack[0x9e], slots);
    h.force_select = pack[0xa1];
    for (usize g = 0; g < 3; ++g) {
        const u8* c = pack + 0xa3 + 8 * g;
        h.groups[g].selected_color = get_nibbles(c);
        h.groups[g].selected_contrast = get_nibbles(c + 2);
        h.groups[g].action_color = get_nibbles(c + 4);
        h.groups[g].action_contrast = get_nibbles(c + 6);
    }
    for (usize i = 0; i < count; ++i) {
        const u8* e = pack + 0xbb + 18 * i;
        HighlightButton b;
        b.color_set = static_cast<u8>(e[0] >> 6);
        b.left = static_cast<u16>(((e[0] & 0x3f) << 4) | (e[1] >> 4));
        b.right = static_cast<u16>(((e[1] & 0x03) << 8) | e[2]);
        b.top = static_cast<u16>(((e[3] & 0x3f) << 4) | (e[4] >> 4));
        b.bottom = static_cast<u16>(((e[4] & 0x03) << 8) | e[5]);
        for (usize k = 0; k < 4; ++k) {
            b.neighbours[k] = static_cast<u8>(e[6 + k] & 0x3f);
        }
        std::memcpy(b.command.bytes.data(), e + 10, 8);
        h.buttons.push_back(b);
    }
    return h;
}

/// Reads the sectors of the cell in blocks and gives the highlight of the first NAV pack that has one.
Result<std::optional<Highlight>> read_cell_highlight(const std::filesystem::path& vob, u32 first_sector,
                                                     u32 last_sector) {
    std::ifstream in(vob, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "The menu VOB " + vob.string() + " could not be opened");
    }
    in.seekg(static_cast<std::streamoff>(first_sector) * static_cast<std::streamoff>(kSectorSize));
    std::vector<u8> sector(kSectorSize);
    for (u32 s = first_sector; s <= last_sector; ++s) {
        in.read(reinterpret_cast<char*>(sector.data()), static_cast<std::streamsize>(sector.size()));
        if (in.gcount() != static_cast<std::streamsize>(sector.size())) {
            break;
        }
        if (auto h = read_highlight(sector.data())) {
            return h;
        }
    }
    return std::optional<Highlight>{};
}

/// Reads the file pack by pack.
Result<ProgramStream> scan_program_stream(const std::filesystem::path& file, s64 frame_ticks,
                                          const std::atomic<bool>* cancel) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "The stream " + file.string() + " could not be opened");
    }
    StreamScanner scanner(frame_ticks);
    std::vector<u8> block(kSectorSize * 512);
    for (;;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The scan was stopped");
        }
        in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(block.size()));
        const auto got = static_cast<usize>(in.gcount());
        if (got % kSectorSize != 0) {
            return fail(ErrorCode::parse, "The stream " + file.string() + " is not made of 2048-byte packs");
        }
        for (usize at = 0; at < got; at += kSectorSize) {
            if (auto r = scanner.add(block.data() + at); !r.ok()) {
                return r.error();
            }
        }
        if (got < block.size()) {
            break;
        }
    }
    return scanner.finish();
}

/// Reads the bytes pack by pack.
Result<ProgramStream> scan_program_stream(const std::vector<u8>& bytes, s64 frame_ticks) {
    if (bytes.size() % kSectorSize != 0) {
        return fail(ErrorCode::parse, "The stream is not made of 2048-byte packs");
    }
    StreamScanner scanner(frame_ticks);
    for (usize at = 0; at < bytes.size(); at += kSectorSize) {
        if (auto r = scanner.add(bytes.data() + at); !r.ok()) {
            return r.error();
        }
    }
    return scanner.finish();
}

/// Finds the VOBU at each span from the times of the VOBUs in the cell.
std::array<u32, 42> vobu_search_pointers(const std::vector<VobUnit>& units, const std::vector<u32>& starts, usize index,
                                         usize cell_first, usize cell_last) {
    constexpr u32 kValid = 0x80000000U;
    constexpr u32 kNone = 0x3fffffffU;
    std::array<u32, 42> out{};
    const s64 now = units[index].start_pts;
    const s64 cell_start = units[cell_first].start_pts;
    const s64 cell_end = units[cell_last].end_pts;
    out[0] = index < cell_last ? kValid | (starts[index + 1] - starts[index]) : 0xbfffffffU;
    for (usize k = 0; k < kSpansHalfSeconds.size(); ++k) {
        const s64 limit = now + kSpansHalfSeconds[k] * 45000;
        u32 value = kNone;
        if (limit < cell_end && index < cell_last) {
            usize j = index + 1;
            while (j < cell_last && units[j + 1].start_pts <= limit) {
                ++j;
            }
            value = kValid | (starts[j] - starts[index]);
        }
        out[1 + k] = value;
    }
    out[20] = index < cell_last ? kValid | (starts[index + 1] - starts[index]) : kNone;
    out[21] = index > cell_first ? kValid | (starts[index] - starts[index - 1]) : kNone;
    for (usize k = 0; k < kSpansHalfSeconds.size(); ++k) {
        const s64 limit = now - kSpansHalfSeconds[kSpansHalfSeconds.size() - 1 - k] * 45000;
        u32 value = kNone;
        if (limit >= cell_start && index > cell_first) {
            usize j = index - 1;
            while (j > cell_first && units[j].start_pts > limit) {
                --j;
            }
            value = kValid | (starts[index] - starts[j]);
        }
        out[22 + k] = value;
    }
    out[41] = index > cell_first ? kValid | (starts[index] - starts[index - 1]) : 0xbfffffffU;
    return out;
}

/// Checks the two private stream 2 packets, clears them and writes the fields.
Result<void> fill_nav_pack(u8* pack, const NavPackData& d) {
    const u8 pci_head[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xd4, 0x00};
    const u8 dsi_head[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xfa, 0x01};
    if (d.unit == nullptr || std::memcmp(pack + 0x26, pci_head, sizeof pci_head) != 0 ||
        std::memcmp(pack + 0x400, dsi_head, sizeof dsi_head) != 0) {
        return fail(ErrorCode::parse, "The sector " + std::to_string(d.lbn) + " is not a NAV pack");
    }
    const auto& u = *d.unit;
    std::memset(pack + 0x2d, 0, 0x400 - 0x2d);
    std::memset(pack + 0x407, 0, kSectorSize - 0x407);
    const s64 frame = d.ntsc ? 3003 : 3600;
    const s64 elapsed_frames = std::max<s64>(0, (u.start_pts - d.cell_start_pts + frame / 2) / frame);

    // PCI general information.
    detail::put32(pack + 0x2d, d.lbn);
    detail::put32(pack + 0x39, static_cast<u32>(u.start_pts));
    detail::put32(pack + 0x3d, static_cast<u32>(u.end_pts));
    if (d.last_in_stream) {
        detail::put32(pack + 0x41, static_cast<u32>(u.end_pts));
    }
    detail::put_bcd_time(pack + 0x45, elapsed_frames, d.ntsc);
    if (d.highlight != nullptr && !d.highlight->buttons.empty()) {
        put_highlight(pack, *d.highlight);
    }

    // DSI general information.
    detail::put32(pack + 0x407, static_cast<u32>(u.scr));
    detail::put32(pack + 0x40b, d.lbn);
    detail::put32(pack + 0x40f, u.sectors - 1);
    for (usize k = 0; k < 3; ++k) {
        detail::put32(pack + 0x413 + 4 * k, u.reference_end[k]);
    }
    detail::put16(pack + 0x41f, d.vob_id);
    pack[0x422] = d.cell_id;
    detail::put_bcd_time(pack + 0x423, elapsed_frames, d.ntsc);
    detail::put32(pack + 0x433, static_cast<u32>(d.vob_start_pts));
    detail::put32(pack + 0x437, static_cast<u32>(d.vob_end_pts));
    for (usize k = 0; k < d.search.size(); ++k) {
        detail::put32(pack + 0x4f1 + 4 * k, d.search[k]);
    }
    detail::put16(pack + 0x599, u.first_audio ? *u.first_audio : 0x3fffU);
    if (u.first_subpicture) {
        detail::put32(pack + 0x5a9, *u.first_subpicture);
    } else if (d.subpicture_stream) {
        detail::put32(pack + 0x5a9, 0x3fffffffU);
    }
    return {};
}

}  // namespace dc::dvd

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/cdi_plan.hpp>

#include <algorithm>

namespace dc::fs {
namespace {

/// The place of one audio sector in the record.
struct AudioSlot {
    u32 sector{0};    ///< The record sector.
    usize stream{0};  ///< The stream index.
    usize block{0};   ///< The sound block index in the stream.
};

/// Gives the user data bytes of one sector of a payload.
u32 payload_capacity(const CdiPayload& p) {
    return p.form2 ? kCdiForm2Bytes : kCdiForm1Bytes;
}

}  // namespace

/// Places the audio sectors at their fixed places, then fills the free places with the payload
/// sectors in input order and with empty sectors, and marks the last sector.
Result<CdiRecordPlan> plan_cdi_record(std::span<const CdiAudioStream> audio, std::span<const CdiPayload> payloads,
                                      const CdiPlanOptions& options) {
    if (options.file_number == 0) {
        return fail(ErrorCode::invalid_argument, "A real-time record needs a file number from 1 to 255.");
    }
    std::vector<AudioSlot> slots;
    for (usize s = 0; s < audio.size(); ++s) {
        const auto& a = audio[s];
        if (a.interleave == 0 || a.channel > 31) {
            return fail(ErrorCode::invalid_argument, "An audio stream has a bad interleave or channel.");
        }
        for (usize b = 0; b < a.sectors.size(); ++b) {
            if (a.sectors[b].size() > kCdiForm2Bytes) {
                return fail(ErrorCode::invalid_argument, "A sound block is longer than 2324 bytes.");
            }
            slots.push_back({static_cast<u32>(a.first + b * a.interleave), s, b});
        }
    }
    std::sort(slots.begin(), slots.end(), [](const AudioSlot& x, const AudioSlot& y) { return x.sector < y.sector; });
    for (usize i = 1; i < slots.size(); ++i) {
        if (slots[i].sector == slots[i - 1].sector) {
            return fail(ErrorCode::invalid_argument, "Two audio streams use the same sector of the record.");
        }
    }
    for (const auto& p : payloads) {
        if (p.channel > 31) {
            return fail(ErrorCode::invalid_argument, "A payload has a channel number above 31.");
        }
    }

    CdiRecordPlan plan;
    auto& rec = plan.record;
    usize next_slot = 0;
    usize payload = 0;
    usize offset = 0;  // Bytes of the current payload already placed.
    u32 sector = 0;
    while (next_slot < slots.size() || payload < payloads.size()) {
        CdiSubheader sub;
        sub.file = options.file_number;
        std::vector<u8> data;
        if (next_slot < slots.size() && slots[next_slot].sector == sector) {
            const auto& slot = slots[next_slot++];
            const auto& a = audio[slot.stream];
            sub.channel = a.channel;
            sub.coding = a.coding;
            sub.submode = cdi_submode::realtime | cdi_submode::form2 | cdi_submode::audio;
            data = a.sectors[slot.block];
            ++plan.audio_sectors;
        } else if (payload < payloads.size()) {
            const auto& p = payloads[payload];
            const usize cap = payload_capacity(p);
            const usize n = std::min(cap, p.bytes.size() - offset);
            data.assign(p.bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                        p.bytes.begin() + static_cast<std::ptrdiff_t>(offset + n));
            offset += n;
            sub.channel = p.channel;
            sub.coding = p.coding;
            sub.submode =
                cdi_submode::realtime | (p.kind == CdiPayloadKind::video ? cdi_submode::video : cdi_submode::data);
            if (p.form2) {
                sub.submode |= cdi_submode::form2;
            }
            ++plan.payload_sectors;
            if (offset >= p.bytes.size()) {
                if (p.trigger) {
                    sub.submode |= cdi_submode::trigger;
                }
                if (p.deadline != 0 && sector >= p.deadline) {
                    plan.late.push_back({payload, p.label, sector, p.deadline});
                }
                ++payload;
                offset = 0;
            }
        } else {
            sub.submode = cdi_submode::realtime | cdi_submode::form2;
            ++plan.empty_sectors;
        }
        rec.subheaders.push_back(sub);
        rec.data.push_back(std::move(data));
        ++sector;
    }
    if (!rec.subheaders.empty()) {
        rec.subheaders.back().submode |= cdi_submode::eor;
        if (options.end_of_file) {
            rec.subheaders.back().submode |= cdi_submode::eof;
        }
    }
    return plan;
}

}  // namespace dc::fs

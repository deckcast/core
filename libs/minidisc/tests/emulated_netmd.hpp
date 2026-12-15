// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated NetMD device for the tests and the benchmarks. It answers the frames of
/// dub/clean-room/minidisc-format.md from a list of tracks in memory.

#include <deckcast/minidisc/netmd.hpp>

#include <algorithm>
#include <deque>
#include <string>
#include <vector>

namespace dc::minidisc::test {

/// A track of the emulated disc.
struct EmulatedTrack {
    std::string title;  ///< The half-width title.
    NetmdTime length;   ///< The length.
    u8 encoding{0x90};  ///< 0x90 SP, 0x92 LP2, 0x93 LP4.
    u8 channels{0x00};  ///< 0 stereo, 1 mono.
};

/// An emulated NetMD device on the USB control endpoint.
class EmulatedNetmd final : public UsbControl {
public:
    std::string disc_title;               ///< The disc title text.
    std::vector<EmulatedTrack> tracks;    ///< The tracks.
    usize max_chunk{0x100};               ///< The most title bytes in one reply (to test long titles).
    s32 interim_replies{0};               ///< The INTERIM replies before each final reply.
    std::vector<std::vector<u8>> frames;  ///< Each frame that the host sent.
    s32 play_mode{-1};                    ///< The last play mode, or -1 after STOP.
    s32 position{0};                      ///< The track of the play position.

    /// Records a frame from the host and makes the reply.
    Result<void> control_out(u8 request_type, u8 request, u16, u16, std::span<const u8> data) override {
        if (request_type != netmd_request::type_out || request != netmd_request::send) {
            return fail(ErrorCode::io, "The emulated device takes only the send request.");
        }
        frames.emplace_back(data.begin(), data.end());
        for (s32 i = 0; i < interim_replies; ++i) {
            std::vector<u8> interim(data.begin(), data.end());
            interim[0] = static_cast<u8>(Response::interim);
            replies_.push_back(interim);
        }
        replies_.push_back(answer(std::vector<u8>(data.begin(), data.end())));
        return {};
    }

    /// Gives the poll status or the next reply.
    Result<std::vector<u8>> control_in(u8 request_type, u8 request, u16, u16, usize length) override {
        if (request_type != netmd_request::type_in) {
            return fail(ErrorCode::io, "The emulated device takes only vendor-in requests.");
        }
        if (request == netmd_request::poll) {
            const usize size = replies_.empty() ? 0 : replies_.front().size();
            return std::vector<u8>{0x00, static_cast<u8>(size ? 0x81 : 0x00), static_cast<u8>(size & 0xFF),
                                   static_cast<u8>(size >> 8)};
        }
        if (request == netmd_request::read && !replies_.empty()) {
            std::vector<u8> reply = replies_.front();
            replies_.pop_front();
            reply.resize(std::min(reply.size(), length));
            return reply;
        }
        return fail(ErrorCode::io, "The emulated device has no reply.");
    }

    /// Returns at once.
    void wait_ms(s32) override {}

private:
    /// Makes the reply to a frame.
    std::vector<u8> answer(std::vector<u8> frame) {
        std::vector<u8> reply = frame;
        reply[0] = static_cast<u8>(Response::accepted);
        const u8 opcode = frame[2];
        const auto u16_at = [&](usize i) { return static_cast<s32>(frame[i] << 8 | frame[i + 1]); };
        switch (opcode) {
            case 0x08:  // OPEN DESCRIPTOR.
                return reply;
            case 0x06: {  // READ INFO BLOCK.
                if (frame[3] == 0x02 && frame[4] == 0x20 && frame[5] == 0x18) {
                    return read_title(frame, u16_at(7));
                }
                if (frame[3] == 0x02 && frame[4] == 0x10) {
                    reply.back() = static_cast<u8>(tracks.size());
                    return reply;
                }
                const s32 track = u16_at(7);
                if (track >= static_cast<s32>(tracks.size())) {
                    reply[0] = static_cast<u8>(Response::rejected);
                    return reply;
                }
                const EmulatedTrack& t = tracks[static_cast<usize>(track)];
                if (frame[10] == 0x00 && frame[11] == 0x01) {  // Track length.
                    reply.resize(reply.size() - 4);
                    for (const s32 v : {t.length.hours, t.length.minutes, t.length.seconds, t.length.frames}) {
                        reply.push_back(static_cast<u8>((v / 10) << 4 | (v % 10)));
                    }
                    return reply;
                }
                if (frame[10] == 0x80 && frame[11] == 0x07) {  // Encoding.
                    reply[reply.size() - 2] = t.encoding;
                    reply[reply.size() - 1] = t.channels;
                    return reply;
                }
                reply[0] = static_cast<u8>(Response::not_implemented);
                return reply;
            }
            case 0x07: {  // WRITE INFO BLOCK: a title.
                const s32 track = u16_at(7);
                const usize length = static_cast<usize>(u16_at(15));
                std::string text(frame.begin() + 21, frame.begin() + 21 + static_cast<std::ptrdiff_t>(length));
                if (u16_at(5) == descriptor::disc_title) {
                    disc_title = text;
                } else if (track < static_cast<s32>(tracks.size())) {
                    tracks[static_cast<usize>(track)].title = text;
                } else {
                    reply[0] = static_cast<u8>(Response::rejected);
                }
                reply.resize(21);
                return reply;
            }
            case 0x40:  // ERASE.
                if (frame[4] == 0x01) {
                    const s32 track = u16_at(9);
                    if (track >= static_cast<s32>(tracks.size())) {
                        reply[0] = static_cast<u8>(Response::rejected);
                        return reply;
                    }
                    tracks.erase(tracks.begin() + track);
                } else {
                    tracks.clear();
                }
                return reply;
            case 0x43: {  // MOVE.
                const s32 from = u16_at(9);
                const s32 to = u16_at(14);
                if (from >= static_cast<s32>(tracks.size()) || to >= static_cast<s32>(tracks.size())) {
                    reply[0] = static_cast<u8>(Response::rejected);
                    return reply;
                }
                EmulatedTrack moved = tracks[static_cast<usize>(from)];
                tracks.erase(tracks.begin() + from);
                tracks.insert(tracks.begin() + to, moved);
                return reply;
            }
            case 0xC3: play_mode = frame[4]; return reply;
            case 0xC5: play_mode = -1; return reply;
            case 0x50: position = u16_at(9); return reply;
            default: reply[0] = static_cast<u8>(Response::not_implemented); return reply;
        }
    }

    /// Makes the reply to a title read, in parts of at most max_chunk bytes.
    std::vector<u8> read_title(const std::vector<u8>& frame, s32 track) {
        const bool disc = (frame[5] << 8 | frame[6]) == descriptor::disc_title;
        std::string text;
        if (disc) {
            text = disc_title;
        } else if (track < static_cast<s32>(tracks.size())) {
            text = tracks[static_cast<usize>(track)].title;
        }
        const usize offset = static_cast<usize>(frame[17] << 8 | frame[18]);
        std::vector<u8> data;
        if (offset == 0) {
            data = {0x00, 0x00, 0x00, 0x00, static_cast<u8>(text.size() >> 8), static_cast<u8>(text.size() & 0xFF)};
            data.insert(data.end(), text.begin(), text.end());
        } else {
            data.assign(text.begin() + static_cast<std::ptrdiff_t>(offset - 6), text.end());
        }
        data.resize(std::min(data.size(), max_chunk));
        std::vector<u8> reply(frame.begin(), frame.begin() + 19);
        reply[0] = static_cast<u8>(Response::stable);
        reply[15] = static_cast<u8>(data.size() >> 8);
        reply[16] = static_cast<u8>(data.size() & 0xFF);
        reply.insert(reply.end(), data.begin(), data.end());
        return reply;
    }

    std::deque<std::vector<u8>> replies_;
};

}  // namespace dc::minidisc::test

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An emulated NetMD device for the tests and the benchmarks. It answers the frames of
/// dub/clean-room/minidisc-format.md from a list of tracks in memory, and the download of
/// dub/clean-room/netmd-download.md with a dummy root key.

#include <deckcast/minidisc/des.hpp>
#include <deckcast/minidisc/netmd.hpp>
#include <deckcast/minidisc/netmd_download.hpp>

#include <algorithm>
#include <array>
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

    // The download.
    std::array<u8, 16> root_key{};        ///< The root key that the EKB gives (a dummy key).
    DesBlock device_nonce{};              ///< The device nonce of sub-command 20.
    std::array<u8, 8> leaf_id{};          ///< The leaf id of sub-command 11.
    DesBlock uuid{};                      ///< The UUID of the next new track.
    bool in_session{false};               ///< True between sub-commands 80 and 81.
    s32 acquired{0};                      ///< Acquire frames less Release frames.
    std::vector<u8> received_kek;         ///< The KEK of sub-command 22.
    std::vector<u8> received_content_id;  ///< The content id of sub-command 22.
    std::vector<u8> downloaded;           ///< The plain audio of the last bulk stream.
    std::vector<usize> bulk_transfers;    ///< The size of each bulk transfer.
    std::vector<s32> committed;           ///< The tracks that sub-command 48 confirmed.

    /// Records a frame from the host and makes the reply.
    Result<void> control_out(u8 request_type, u8 request, u16, u16, std::span<const u8> data) override {
        if (request_type != netmd_request::type_out || request != netmd_request::send) {
            return fail(ErrorCode::io, "The emulated device takes only the send request.");
        }
        frames.emplace_back(data.begin(), data.end());
        if (is_secure(data) && data[10] == secure::send_track) {
            return start_track(std::vector<u8>(data.begin(), data.end()));
        }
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

    /// Receives a part of the bulk stream. After the last part, it decrypts the audio, adds the track
    /// and makes the final reply of sub-command 28.
    Result<void> bulk_out(u8 endpoint, std::span<const u8> data) override {
        if (endpoint != netmd_bulk_out_endpoint || pending_track_.empty()) {
            return fail(ErrorCode::io, "The emulated device does not expect bulk data.");
        }
        bulk_transfers.push_back(data.size());
        bulk_.insert(bulk_.end(), data.begin(), data.end());
        if (bulk_.size() < expected_bulk_) {
            return {};
        }
        if (bulk_.size() > expected_bulk_) {
            return fail(ErrorCode::io, "The emulated device got too many bulk bytes.");
        }
        u64 length = 0;
        for (usize i = 0; i < 8; ++i) {
            length = length << 8 | bulk_[i];
        }
        DesBlock wrapped{};
        DesBlock iv{};
        std::copy_n(bulk_.begin() + 8, 8, wrapped.begin());
        std::copy_n(bulk_.begin() + 16, 8, iv.begin());
        const DesBlock data_key = Des(std::span<const u8, 8>(received_kek.data(), 8)).encrypt(wrapped);
        downloaded.assign(bulk_.begin() + bulk_header_size, bulk_.end());
        Des(data_key).decrypt_cbc(downloaded, iv);
        if (length != downloaded.size()) {
            return fail(ErrorCode::io, "The bulk header of the emulated device has a wrong length.");
        }
        const u8 disc = pending_track_[21];
        EmulatedTrack track;
        track.encoding = disc == 0x00 ? 0x93 : disc == 0x02 ? 0x92 : 0x90;
        track.channels = disc == 0x04 ? 0x01 : 0x00;
        tracks.push_back(track);
        const u16 number = static_cast<u16>(tracks.size() - 1);

        std::array<u8, 32> q{};
        std::copy(uuid.begin(), uuid.end(), q.begin());
        std::copy(received_content_id.begin(), received_content_id.end(), q.begin() + 12);
        DesBlock zero{};
        Des(session_key_).encrypt_cbc(q, zero);
        std::vector<u8> reply = pending_track_;
        reply[0] = static_cast<u8>(Response::accepted);
        reply[11] = 0x00;
        reply[17] = static_cast<u8>(number >> 8);
        reply[18] = static_cast<u8>(number & 0xFF);
        reply.insert(reply.end(), q.begin(), q.end());
        replies_.push_back(reply);
        pending_track_.clear();
        bulk_.clear();
        return {};
    }

private:
    /// Tells if a frame is a secure command.
    static bool is_secure(std::span<const u8> frame) {
        return frame.size() >= 12 && frame[1] == 0x18 && frame[2] == 0x00 && frame[6] == 0xF0 && frame[7] == 0x03 &&
               frame[8] == 0x01 && frame[9] == 0x03;
    }

    /// Makes the INTERIM reply of sub-command 28 and waits for the bulk stream.
    Result<void> start_track(std::vector<u8> frame) {
        std::vector<u8> reply = frame;
        if (!in_session || received_kek.empty() || frame.size() != 30) {
            reply[0] = static_cast<u8>(Response::rejected);
            replies_.push_back(reply);
            return {};
        }
        reply[0] = static_cast<u8>(Response::interim);
        reply[11] = 0x00;
        reply[17] = 0x00;
        reply[18] = 0x01;
        replies_.push_back(reply);
        expected_bulk_ = static_cast<usize>(frame[26]) << 24 | static_cast<usize>(frame[27]) << 16 |
                         static_cast<usize>(frame[28]) << 8 | frame[29];
        pending_track_ = std::move(frame);
        bulk_.clear();
        return {};
    }

    /// Makes the reply to a secure command.
    std::vector<u8> answer_secure(std::vector<u8> frame) {
        std::vector<u8> reply(frame.begin(), frame.begin() + 12);
        reply[0] = static_cast<u8>(Response::accepted);
        reply[11] = 0x00;
        const auto reject = [&] {
            reply[0] = static_cast<u8>(Response::rejected);
            return reply;
        };
        const std::span<const u8> payload(frame.data() + 12, frame.size() - 12);
        switch (frame[10]) {
            case secure::enter_session:
                if (in_session) {
                    return reject();
                }
                in_session = true;
                return reply;
            case secure::leave_session: in_session = false; return reply;
            case secure::disable_protection: reply.insert(reply.end(), {0x00, 0x01}); return reply;
            case secure::get_leaf_id:
                if (!in_session) {
                    return reject();
                }
                reply.insert(reply.end(), leaf_id.begin(), leaf_id.end());
                return reply;
            case secure::send_key_data:
                if (!in_session || payload.size() < 22 + 16 + 24) {
                    return reject();
                }
                reply[11] = 0x01;
                reply.insert(reply.end(), payload.begin(), payload.begin() + 6);
                return reply;
            case secure::exchange_nonces: {
                if (!in_session || payload.size() != 11) {
                    return reject();
                }
                DesBlock host{};
                std::copy_n(payload.begin() + 3, 8, host.begin());
                session_key_ = session_key(root_key, host, device_nonce);
                reply.insert(reply.end(), {0x00, 0x00, 0x00});
                reply.insert(reply.end(), device_nonce.begin(), device_nonce.end());
                return reply;
            }
            case secure::forget_session_key:
                session_key_ = {};
                reply.insert(reply.end(), {0x00, 0x00, 0x00});
                return reply;
            case secure::setup_download: {
                if (!in_session || payload.size() != 34) {
                    return reject();
                }
                std::array<u8, 32> plain{};
                std::copy_n(payload.begin() + 2, 32, plain.begin());
                DesBlock iv{};
                Des(session_key_).decrypt_cbc(plain, iv);
                if (plain[0] != 0x01 || plain[1] != 0x01 || plain[2] != 0x01 || plain[3] != 0x01) {
                    return reject();
                }
                received_content_id.assign(plain.begin() + 4, plain.begin() + 24);
                received_kek.assign(plain.begin() + 24, plain.end());
                reply.insert(reply.end(), {0x00, 0x00});
                return reply;
            }
            case secure::commit_track: {
                if (!in_session || payload.size() != 13) {
                    return reject();
                }
                const DesBlock expected = Des(session_key_).encrypt(DesBlock{});
                if (!std::equal(expected.begin(), expected.end(), payload.begin() + 5)) {
                    return reject();
                }
                committed.push_back(payload[3] << 8 | payload[4]);
                reply.insert(reply.end(), payload.begin(), payload.begin() + 5);
                return reply;
            }
            default: reply[0] = static_cast<u8>(Response::not_implemented); return reply;
        }
    }

    /// Makes the reply to a frame.
    std::vector<u8> answer(std::vector<u8> frame) {
        if (is_secure(frame)) {
            return answer_secure(std::move(frame));
        }
        std::vector<u8> reply = frame;
        reply[0] = static_cast<u8>(Response::accepted);
        if (frame.size() == 16 && frame[1] == 0xFF && frame[2] == 0x01) {  // Acquire or Release.
            acquired += frame[3] == 0x0C ? 1 : -1;
            return reply;
        }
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
    DesBlock session_key_{};
    std::vector<u8> pending_track_;
    std::vector<u8> bulk_;
    usize expected_bulk_{0};
};

}  // namespace dc::minidisc::test

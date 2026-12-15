// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/netmd_download.hpp>
#include <deckcast/minidisc/netmd_keys.hpp>

#include <algorithm>
#include <random>
#include <string>

namespace dc::minidisc {
namespace {

// The secure command header up to the sub-command: CONTROL, the MiniDisc subunit, VENDOR-DEPENDENT,
// the Sony company id and the secure command set.
constexpr u8 secure_header[] = {0x00, 0x18, 0x00, 0x08, 0x00, 0x46, 0xF0, 0x03, 0x01, 0x03};

// The offset of the sub-command, the status byte and the payload in a secure frame.
constexpr usize sub_command_at = 10;
constexpr usize status_at = 11;
constexpr usize payload_at = 12;

// The size of the payload of the final reply of 28 before R, and the size of R.
constexpr usize track_reply_fields = 18;
constexpr usize track_reply_data = 32;

// The USB product id of the decks that can need the alternative EKB.
constexpr u16 alternative_ekb_product = 0x0081;

/// Appends a big-endian u16.
void put_u16(std::vector<u8>& out, u32 value) {
    out.push_back(static_cast<u8>(value >> 8));
    out.push_back(static_cast<u8>(value & 0xFF));
}

/// Appends a big-endian u32.
void put_u32(std::vector<u8>& out, u32 value) {
    put_u16(out, value >> 16);
    put_u16(out, value & 0xFFFF);
}

/// Reads a big-endian u32 from 4 bytes.
u32 get_u32(std::span<const u8> data) {
    return static_cast<u32>(data[0]) << 24 | static_cast<u32>(data[1]) << 16 | static_cast<u32>(data[2]) << 8 | data[3];
}

/// Copies a key-file entry of a fixed size into out. It fails with invalid_argument when the entry is
/// missing or has another size.
Result<void> copy_entry(const std::function<std::span<const u8>(std::string_view)>& lookup, std::string_view name,
                        std::span<u8> out) {
    const std::span<const u8> value = lookup(name);
    if (value.size() != out.size()) {
        return fail(ErrorCode::invalid_argument, "The NetMD key entry " + std::string(name) + " must have " +
                                                     std::to_string(out.size()) + " bytes, not " +
                                                     std::to_string(value.size()) + ".");
    }
    std::copy(value.begin(), value.end(), out.begin());
    return {};
}

/// Reads an EKB from the key-file entries with a prefix ("" or "alt_").
Result<Ekb> load_ekb(const std::function<std::span<const u8>(std::string_view)>& lookup, const std::string& prefix) {
    Ekb ekb;
    std::array<u8, 4> id{};
    std::array<u8, 4> depth{};
    for (const auto& [name, out] : {std::pair<std::string, std::span<u8>>{"root_key", ekb.root_key},
                                    {"ekb_id", id},
                                    {"ekb_depth", depth},
                                    {"ekb_signature", ekb.signature}}) {
        if (auto copied = copy_entry(lookup, prefix + name, out); !copied) {
            return copied.error();
        }
    }
    ekb.id = get_u32(id);
    ekb.depth = get_u32(depth);
    const std::span<const u8> chain = lookup(prefix + "ekb_chain");
    if (chain.empty() || chain.size() % 16 != 0) {
        return fail(ErrorCode::invalid_argument,
                    "The NetMD key entry " + prefix + "ekb_chain must have 16 bytes for each key.");
    }
    ekb.chain.assign(chain.begin(), chain.end());
    return ekb;
}

/// Checks the reply to a secure command and gives its payload. status is the expected status byte, or
/// -1 for any value.
Result<std::span<const u8>> secure_payload(const std::vector<u8>& reply, u8 sub_command, s32 status) {
    if (reply.size() < payload_at || reply[sub_command_at] != sub_command) {
        return fail(ErrorCode::parse, "The reply to a NetMD secure command has a wrong header.");
    }
    if (status >= 0 && reply[status_at] != static_cast<u8>(status)) {
        return fail(ErrorCode::conflict, "The NetMD device gave a secure status that is not a success.");
    }
    return std::span<const u8>(reply).subspan(payload_at);
}

/// Fills a span with random bytes from std::random_device.
void system_random(std::span<u8> out) {
    std::random_device device;
    for (u8& byte : out) {
        byte = static_cast<u8>(device());
    }
}

/// Pads data with zero bytes to whole wire frames and fills the counts of a wire track.
Result<WireTrack> pad_track(WireTrack track) {
    const usize frame = wire_frame_size(track.wire);
    const usize frames = (track.data.size() + frame - 1) / frame;
    if (frames > 0xFFFFFFFFu / frame) {
        return fail(ErrorCode::invalid_argument, "The NetMD track is too long for one download.");
    }
    track.frame_count = static_cast<u32>(frames);
    track.data.resize(frames * frame, 0);
    return track;
}

/// Does the steps of a download inside a secure session that is open.
Result<TrackReceipt> download_in_session(NetmdDevice& device, const DownloadKeys& keys, const WireTrack& track,
                                         std::string_view title, const DownloadOptions& options,
                                         const std::function<void(std::span<u8>)>& random) {
    // Select and send the EKB.
    auto leaf = device.exchange(secure_frame(secure::get_leaf_id));
    if (!leaf) {
        return leaf.error();
    }
    auto leaf_id = secure_payload(leaf.value(), secure::get_leaf_id, 0);
    if (!leaf_id) {
        return leaf_id.error();
    }
    const Ekb& ekb = select_ekb(keys, leaf_id.value(), options.product_id);
    auto ekb_frame = send_key_data_frame(ekb);
    if (!ekb_frame) {
        return ekb_frame.error();
    }
    auto ekb_reply = device.exchange(ekb_frame.value());
    if (!ekb_reply) {
        return ekb_reply.error();
    }
    if (auto checked = secure_payload(ekb_reply.value(), secure::send_key_data, 1); !checked) {
        return checked.error();
    }

    // Exchange the nonces and make the session key.
    DesBlock host_nonce{};
    random(host_nonce);
    auto nonces = device.exchange(exchange_nonces_frame(host_nonce));
    if (!nonces) {
        return nonces.error();
    }
    auto nonce_payload = secure_payload(nonces.value(), secure::exchange_nonces, -1);
    if (!nonce_payload) {
        return nonce_payload.error();
    }
    if (nonce_payload.value().size() < 11) {
        return fail(ErrorCode::parse, "The NetMD nonce reply is too short.");
    }
    DesBlock device_nonce{};
    std::copy_n(nonce_payload.value().begin() + 3, 8, device_nonce.begin());
    const DesBlock key = session_key(ekb.root_key, host_nonce, device_nonce);

    auto setup = device.exchange(setup_download_frame(key, keys.content_id, keys.kek));
    if (!setup) {
        return setup.error();
    }
    if (auto checked = secure_payload(setup.value(), secure::setup_download, 0); !checked) {
        return checked.error();
    }

    // Send the track: the command, the INTERIM reply, the bulk stream, the final reply.
    DesBlock data_key{};
    random(data_key);
    BulkStream stream(track.data.size(), keys.kek, data_key, DesBlock{});
    const std::vector<u8> track_frame = send_track_frame(track.wire, track.disc, track.frame_count);
    device.wait(options.settle_ms);
    auto first = device.begin(track_frame);
    if (!first) {
        return first.error();
    }
    if (first.value()[0] != static_cast<u8>(Response::interim)) {
        return fail(ErrorCode::parse, "The NetMD device did not give an INTERIM reply to the track command.");
    }
    device.wait(options.settle_ms);
    const usize transfer = std::max<usize>(options.transfer_size & ~usize{7}, 64);
    std::vector<u8> buffer;
    buffer.reserve(transfer);
    const auto header = stream.header();
    buffer.assign(header.begin(), header.end());
    usize sent = 0;
    while (sent < track.data.size() || !buffer.empty()) {
        const usize take = std::min(transfer - buffer.size(), track.data.size() - sent);
        const usize start = buffer.size();
        buffer.insert(buffer.end(), track.data.begin() + static_cast<std::ptrdiff_t>(sent),
                      track.data.begin() + static_cast<std::ptrdiff_t>(sent + take));
        stream.encrypt(std::span<u8>(buffer).subspan(start));
        sent += take;
        if (auto out = device.send_bulk(buffer); !out) {
            return out.error();
        }
        buffer.clear();
    }
    auto final_reply = device.finish(track_frame);
    if (!final_reply) {
        return final_reply.error();
    }
    auto receipt = parse_send_track_reply(final_reply.value(), key);
    if (!receipt) {
        return receipt.error();
    }
    (void)device.poll();  // The sources poll once more and ignore the result.

    // The title, then the commit.
    if (!title.empty()) {
        if (auto titled = device.set_track_title(receipt.value().track, title); !titled) {
            return titled.error();
        }
    }
    auto commit = device.exchange(commit_track_frame(receipt.value().track, key));
    if (!commit) {
        return commit.error();
    }
    if (auto checked = secure_payload(commit.value(), secure::commit_track, 0); !checked) {
        return checked.error();
    }
    return receipt;
}

}  // namespace

/// Gives the size in bytes of one wire frame of a wire format.
usize wire_frame_size(WireFormat format) noexcept {
    switch (format) {
        case WireFormat::pcm: return 2048;
        case WireFormat::lp2: return 192;
        case WireFormat::atrac3_105: return 152;
        case WireFormat::lp4: return 96;
    }
    return 2048;
}

/// Gives the normal disc format of a wire format.
DiscFormat default_disc_format(WireFormat format) noexcept {
    switch (format) {
        case WireFormat::pcm: return DiscFormat::sp_stereo;
        case WireFormat::lp2:
        case WireFormat::atrac3_105: return DiscFormat::lp2;
        case WireFormat::lp4: return DiscFormat::lp4;
    }
    return DiscFormat::sp_stereo;
}

/// Reads the download keys with a function that gives a key-file entry by name.
Result<DownloadKeys> load_download_keys(const std::function<std::span<const u8>(std::string_view)>& lookup) {
    if (lookup("root_key").empty()) {
        return fail(ErrorCode::unsupported,
                    "This build has no NetMD download keys. See docs/building.md, \"NetMD download keys\".");
    }
    DownloadKeys keys;
    auto main = load_ekb(lookup, "");
    if (!main) {
        return main.error();
    }
    keys.main = std::move(main).value();
    if (!lookup("alt_root_key").empty()) {
        auto alternative = load_ekb(lookup, "alt_");
        if (!alternative) {
            return alternative.error();
        }
        keys.alternative = std::move(alternative).value();
    }
    if (auto copied = copy_entry(lookup, "kek", keys.kek); !copied) {
        return copied.error();
    }
    if (auto copied = copy_entry(lookup, "content_id", keys.content_id); !copied) {
        return copied.error();
    }
    return keys;
}

/// Gives the keys that the build has.
Result<DownloadKeys> built_in_download_keys() {
    return load_download_keys([](std::string_view name) { return netmd_key(name); });
}

/// Selects the EKB for a device.
const Ekb& select_ekb(const DownloadKeys& keys, std::span<const u8> leaf_id, u16 product_id) noexcept {
    const bool blank_leaf =
        leaf_id.size() >= 8 && std::all_of(leaf_id.begin(), leaf_id.begin() + 8, [](u8 b) { return b == 0xFF; });
    if (keys.alternative && blank_leaf && product_id == alternative_ekb_product) {
        return *keys.alternative;
    }
    return keys.main;
}

/// Makes a secure command frame.
std::vector<u8> secure_frame(u8 sub_command, std::span<const u8> payload) {
    std::vector<u8> frame(std::begin(secure_header), std::end(secure_header));
    frame.push_back(sub_command);
    frame.push_back(0xFF);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

/// Makes the Acquire frame of the unit.
std::vector<u8> acquire_frame() {
    std::vector<u8> frame{0x00, 0xFF, 0x01, 0x0C};
    frame.resize(16, 0xFF);
    return frame;
}

/// Makes the Release frame of the unit.
std::vector<u8> release_frame() {
    std::vector<u8> frame{0x00, 0xFF, 0x01, 0x00};
    frame.resize(16, 0xFF);
    return frame;
}

/// Makes the frame of sub-command 2B with the value 1.
std::vector<u8> disable_protection_frame() {
    constexpr u8 payload[] = {0x00, 0x01};
    return secure_frame(secure::disable_protection, payload);
}

/// Makes the frame of sub-command 12: send the EKB.
Result<std::vector<u8>> send_key_data_frame(const Ekb& ekb) {
    if (ekb.chain.empty() || ekb.chain.size() % 16 != 0 || ekb.chain.size() > 16 * 255) {
        return fail(ErrorCode::invalid_argument, "The EKB key chain must have 1 to 255 keys of 16 bytes.");
    }
    const u32 keys = static_cast<u32>(ekb.chain.size() / 16);
    const u32 data_length = 16 + 16 * keys + 24;
    std::vector<u8> payload;
    payload.reserve(22 + ekb.chain.size() + ekb.signature.size());
    put_u16(payload, data_length);
    put_u16(payload, 0);
    put_u16(payload, data_length);
    put_u32(payload, keys);
    put_u32(payload, ekb.depth);
    put_u32(payload, ekb.id);
    put_u32(payload, 0);
    payload.insert(payload.end(), ekb.chain.begin(), ekb.chain.end());
    payload.insert(payload.end(), ekb.signature.begin(), ekb.signature.end());
    return secure_frame(secure::send_key_data, payload);
}

/// Makes the frame of sub-command 20 with the host nonce.
std::vector<u8> exchange_nonces_frame(const DesBlock& host_nonce) {
    std::vector<u8> payload{0x00, 0x00, 0x00};
    payload.insert(payload.end(), host_nonce.begin(), host_nonce.end());
    return secure_frame(secure::exchange_nonces, payload);
}

/// Makes the frame of sub-command 21.
std::vector<u8> forget_session_key_frame() {
    constexpr u8 payload[] = {0x00, 0x00, 0x00};
    return secure_frame(secure::forget_session_key, payload);
}

/// Calculates the session key.
DesBlock session_key(std::span<const u8, 16> root_key, const DesBlock& host_nonce,
                     const DesBlock& device_nonce) noexcept {
    std::array<u8, 16> nonces{};
    std::copy(host_nonce.begin(), host_nonce.end(), nonces.begin());
    std::copy(device_nonce.begin(), device_nonce.end(), nonces.begin() + 8);
    return retail_mac(root_key, nonces);
}

/// Makes the frame of sub-command 22.
std::vector<u8> setup_download_frame(const DesBlock& session_key, std::span<const u8, 20> content_id,
                                     const DesBlock& kek) {
    std::array<u8, 32> plain{0x01, 0x01, 0x01, 0x01};
    std::copy(content_id.begin(), content_id.end(), plain.begin() + 4);
    std::copy(kek.begin(), kek.end(), plain.begin() + 24);
    DesBlock iv{};
    Des(session_key).encrypt_cbc(plain, iv);
    std::vector<u8> payload{0x00, 0x00};
    payload.insert(payload.end(), plain.begin(), plain.end());
    return secure_frame(secure::setup_download, payload);
}

/// Makes the frame of sub-command 28.
std::vector<u8> send_track_frame(WireFormat wire, DiscFormat disc, u32 frame_count) {
    const u64 total = static_cast<u64>(frame_count) * wire_frame_size(wire) + bulk_header_size;
    std::vector<u8> payload{
        0x00, 0x01, 0x00, 0x10, 0x01, 0xFF, 0xFF, 0x00, static_cast<u8>(wire), static_cast<u8>(disc)};
    put_u32(payload, frame_count);
    put_u32(payload, static_cast<u32>(total));
    return secure_frame(secure::send_track, payload);
}

/// Makes the frame of sub-command 48.
std::vector<u8> commit_track_frame(u16 track, const DesBlock& session_key) {
    std::vector<u8> payload{0x00, 0x10, 0x01};
    put_u16(payload, track);
    const DesBlock authenticator = Des(session_key).encrypt(DesBlock{});
    payload.insert(payload.end(), authenticator.begin(), authenticator.end());
    return secure_frame(secure::commit_track, payload);
}

/// Reads the final reply of sub-command 28.
Result<TrackReceipt> parse_send_track_reply(std::span<const u8> reply, const DesBlock& session_key) {
    if (reply.size() < payload_at + track_reply_fields + track_reply_data ||
        reply[sub_command_at] != secure::send_track) {
        return fail(ErrorCode::parse, "The final reply to the NetMD track command is too short.");
    }
    const std::span<const u8> payload = reply.subspan(payload_at);
    TrackReceipt receipt;
    receipt.track = static_cast<u16>(payload[5] << 8 | payload[6]);
    std::array<u8, track_reply_data> data{};
    std::copy_n(payload.begin() + track_reply_fields, track_reply_data, data.begin());
    DesBlock iv{};
    Des(session_key).decrypt_cbc(data, iv);
    std::copy_n(data.begin(), 8, receipt.uuid.begin());
    std::copy_n(data.begin() + 12, 20, receipt.content_id.begin());
    return receipt;
}

/// Makes a wire track from 16-bit stereo PCM.
Result<WireTrack> make_pcm_track(std::span<const s16> interleaved, DiscFormat disc) {
    if (interleaved.empty() || interleaved.size() % 2 != 0) {
        return fail(ErrorCode::invalid_argument, "NetMD PCM needs a whole number of stereo sample pairs.");
    }
    if (disc != DiscFormat::sp_stereo && disc != DiscFormat::sp_mono) {
        return fail(ErrorCode::invalid_argument, "NetMD PCM goes only to an SP track.");
    }
    WireTrack track;
    track.wire = WireFormat::pcm;
    track.disc = disc;
    track.data.resize(interleaved.size() * 2);
    u8* out = track.data.data();
    for (const s16 sample : interleaved) {
        const u16 value = static_cast<u16>(sample);
        *out++ = static_cast<u8>(value >> 8);
        *out++ = static_cast<u8>(value & 0xFF);
    }
    return pad_track(std::move(track));
}

/// Makes a wire track from ATRAC3 frames.
Result<WireTrack> make_atrac3_track(WireFormat wire, std::span<const u8> frames) {
    if (wire == WireFormat::pcm) {
        return fail(ErrorCode::invalid_argument, "Use make_pcm_track() for PCM.");
    }
    if (frames.empty()) {
        return fail(ErrorCode::invalid_argument, "The ATRAC3 track has no data.");
    }
    WireTrack track;
    track.wire = wire;
    track.disc = default_disc_format(wire);
    track.data.assign(frames.begin(), frames.end());
    return pad_track(std::move(track));
}

/// Makes a stream for audio_length bytes of padded audio.
BulkStream::BulkStream(u64 audio_length, const DesBlock& kek, const DesBlock& data_key, const DesBlock& iv) noexcept
    : audio_length_(audio_length),
      wrapped_key_(Des(kek).decrypt(data_key)),
      first_iv_(iv),
      chain_(iv),
      data_key_(data_key) {}

/// Gives the header of the bulk stream.
std::array<u8, bulk_header_size> BulkStream::header() const noexcept {
    std::array<u8, bulk_header_size> out{};
    for (usize i = 0; i < 8; ++i) {
        out[i] = static_cast<u8>(audio_length_ >> (56 - 8 * i));
    }
    std::copy(wrapped_key_.begin(), wrapped_key_.end(), out.begin() + 8);
    std::copy(first_iv_.begin(), first_iv_.end(), out.begin() + 16);
    return out;
}

/// Encrypts the next part of the audio in place.
void BulkStream::encrypt(std::span<u8> audio) noexcept {
    data_key_.encrypt_cbc(audio, chain_);
}

/// Sends a track to a NetMD device in one secure session.
Result<TrackReceipt> download_track(NetmdDevice& device, const DownloadKeys& keys, const WireTrack& track,
                                    std::string_view title, const DownloadOptions& options) {
    if (track.data.empty() ||
        track.data.size() != static_cast<usize>(track.frame_count) * wire_frame_size(track.wire)) {
        return fail(ErrorCode::invalid_argument, "The NetMD wire track is empty or not padded to whole frames.");
    }
    const std::function<void(std::span<u8>)> random = options.random ? options.random : system_random;

    // End a session that another program left open. The errors do not matter.
    (void)device.exchange(forget_session_key_frame());
    (void)device.exchange(secure_frame(secure::leave_session));
    auto acquired = device.exchange(acquire_frame());
    if (!acquired && acquired.error().code != ErrorCode::unsupported) {
        return acquired.error();
    }
    (void)device.exchange(disable_protection_frame());  // Some devices refuse it. That is not an error.

    Result<TrackReceipt> result = fail(ErrorCode::internal, "The NetMD download did not start.");
    auto entered = device.exchange(secure_frame(secure::enter_session));
    if (!entered) {
        result = entered.error();
    } else if (auto checked = secure_payload(entered.value(), secure::enter_session, 0); !checked) {
        result = checked.error();
    } else {
        result = download_in_session(device, keys, track, title, options, random);
    }

    // End the session and release the device in all cases.
    (void)device.exchange(forget_session_key_frame());
    auto left = device.exchange(secure_frame(secure::leave_session));
    if (acquired) {
        (void)device.exchange(release_frame());
    }
    if (result && !left) {
        return left.error();
    }
    return result;
}

}  // namespace dc::minidisc

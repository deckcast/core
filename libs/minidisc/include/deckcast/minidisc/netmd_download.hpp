// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The NetMD download: it sends a new track from the computer to a NetMD device. This header has the
/// secure command frames, the key exchange, the bulk data stream and the full download sequence. See
/// dub/clean-room/netmd-download.md.
///
/// The download needs keys. They are not in the source tree: see netmd_keys.hpp and
/// docs/building.md. Without the keys, built_in_download_keys() fails with unsupported.
///
/// A download takes as long as the USB transfer. Do not use it on the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/minidisc/des.hpp>
#include <deckcast/minidisc/netmd.hpp>

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace dc::minidisc {

/// The sub-commands of the secure command set.
namespace secure {
inline constexpr u8 get_leaf_id = 0x11;         ///< Read the leaf id of the device.
inline constexpr u8 send_key_data = 0x12;       ///< Send the key data (EKB).
inline constexpr u8 exchange_nonces = 0x20;     ///< Exchange the nonces of the session key.
inline constexpr u8 forget_session_key = 0x21;  ///< Discard the session key.
inline constexpr u8 setup_download = 0x22;      ///< Send the content id and the KEK.
inline constexpr u8 send_track = 0x28;          ///< Send the audio of a track.
inline constexpr u8 disable_protection = 0x2B;  ///< Disable the protection of new tracks.
inline constexpr u8 commit_track = 0x48;        ///< Confirm the new track.
inline constexpr u8 enter_session = 0x80;       ///< Start a secure session.
inline constexpr u8 leave_session = 0x81;       ///< End a secure session.
}  // namespace secure

/// The format of the audio on the USB bulk pipe.
enum class WireFormat : u8 {
    pcm = 0x00,         ///< 16-bit stereo PCM, big-endian. The device encodes it to SP.
    lp2 = 0x94,         ///< ATRAC3 at 132 kbit/s.
    atrac3_105 = 0x90,  ///< ATRAC3 at 105 kbit/s.
    lp4 = 0xA8,         ///< ATRAC3 at 66 kbit/s.
};

/// The mode of the new track on the disc.
enum class DiscFormat : u8 {
    lp4 = 0x00,        ///< LP4.
    lp2 = 0x02,        ///< LP2 (also for ATRAC3 at 105 kbit/s).
    sp_mono = 0x04,    ///< SP mono. Not tested on a device.
    sp_stereo = 0x06,  ///< SP stereo.
};

/// Gives the size in bytes of one wire frame of a wire format: 2048, 192, 152 or 96.
[[nodiscard]] usize wire_frame_size(WireFormat format) noexcept;

/// Gives the normal disc format of a wire format.
[[nodiscard]] DiscFormat default_disc_format(WireFormat format) noexcept;

/// The key data (EKB) that the device uses to find the root key.
struct Ekb {
    std::array<u8, 16> root_key{};   ///< The root key. Bytes 0 to 7 are K1, 8 to 15 are K2.
    u32 id{0};                       ///< The EKB id.
    u32 depth{0};                    ///< The depth of the key tree.
    std::vector<u8> chain;           ///< The key chain: 16 bytes for each key.
    std::array<u8, 24> signature{};  ///< The signature.
};

/// The keys of the download.
struct DownloadKeys {
    Ekb main;                         ///< The EKB for all devices.
    std::optional<Ekb> alternative;   ///< The EKB for decks with a damaged key store (optional).
    DesBlock kek{};                   ///< The key-encryption key.
    std::array<u8, 20> content_id{};  ///< The content id.
};

/// Reads the download keys with a function that gives a key-file entry by name, or an empty span.
/// It fails with unsupported when there is no root_key, and with invalid_argument when an entry is
/// missing or has a wrong length. The error text does not show key values.
[[nodiscard]] Result<DownloadKeys> load_download_keys(
    const std::function<std::span<const u8>(std::string_view)>& lookup);

/// Gives the keys that the build has (netmd_key()). It fails with unsupported in a build without keys.
[[nodiscard]] Result<DownloadKeys> built_in_download_keys();

/// Selects the EKB for a device: the alternative EKB when all bytes of the leaf id are FF, the USB
/// product id is 0x0081 and the keys have an alternative EKB. Otherwise the main EKB.
[[nodiscard]] const Ekb& select_ekb(const DownloadKeys& keys, std::span<const u8> leaf_id, u16 product_id) noexcept;

/// Makes a secure command frame: the Sony vendor-dependent header, the sub-command, FF and the payload.
[[nodiscard]] std::vector<u8> secure_frame(u8 sub_command, std::span<const u8> payload = {});

/// Makes the Acquire frame of the unit (subunit FF).
[[nodiscard]] std::vector<u8> acquire_frame();

/// Makes the Release frame of the unit (subunit FF).
[[nodiscard]] std::vector<u8> release_frame();

/// Makes the frame of sub-command 2B with the value 1: disable the protection of new tracks.
[[nodiscard]] std::vector<u8> disable_protection_frame();

/// Makes the frame of sub-command 12: send the EKB. It fails with invalid_argument when the chain is
/// empty or is not a multiple of 16 bytes.
[[nodiscard]] Result<std::vector<u8>> send_key_data_frame(const Ekb& ekb);

/// Makes the frame of sub-command 20 with the host nonce.
[[nodiscard]] std::vector<u8> exchange_nonces_frame(const DesBlock& host_nonce);

/// Makes the frame of sub-command 21: discard the session key.
[[nodiscard]] std::vector<u8> forget_session_key_frame();

/// Calculates the session key: the retail MAC of host nonce and device nonce with the root key.
[[nodiscard]] DesBlock session_key(std::span<const u8, 16> root_key, const DesBlock& host_nonce,
                                   const DesBlock& device_nonce) noexcept;

/// Makes the frame of sub-command 22: the content id and the KEK, encrypted with the session key.
[[nodiscard]] std::vector<u8> setup_download_frame(const DesBlock& session_key, std::span<const u8, 20> content_id,
                                                   const DesBlock& kek);

/// Makes the frame of sub-command 28: send a track of frame_count wire frames.
[[nodiscard]] std::vector<u8> send_track_frame(WireFormat wire, DiscFormat disc, u32 frame_count);

/// Makes the frame of sub-command 48: confirm a track. track starts at 0.
[[nodiscard]] std::vector<u8> commit_track_frame(u16 track, const DesBlock& session_key);

/// The data that the device gives in the final reply of sub-command 28.
struct TrackReceipt {
    u16 track{0};                     ///< The number of the new track, from 0.
    DesBlock uuid{};                  ///< The UUID that the device keeps with the track.
    std::array<u8, 20> content_id{};  ///< The content id. It is the same as the content id of 22.
};

/// Reads the final reply of sub-command 28 and decrypts its data with the session key. It fails with
/// parse when the reply is too short.
[[nodiscard]] Result<TrackReceipt> parse_send_track_reply(std::span<const u8> reply, const DesBlock& session_key);

/// The audio of a track, ready for the wire: padded with zero bytes to whole wire frames.
struct WireTrack {
    WireFormat wire{WireFormat::pcm};        ///< The wire format.
    DiscFormat disc{DiscFormat::sp_stereo};  ///< The mode on the disc.
    u32 frame_count{0};                      ///< The number of wire frames.
    std::vector<u8> data;                    ///< The padded plain audio: frame_count wire frames.
};

/// Makes a wire track from 16-bit stereo PCM at 44100 Hz (left, right, left, ...). The samples are
/// sent big-endian. disc must be sp_stereo or sp_mono. It fails with invalid_argument for no samples,
/// an odd count or another disc format.
[[nodiscard]] Result<WireTrack> make_pcm_track(std::span<const s16> interleaved,
                                               DiscFormat disc = DiscFormat::sp_stereo);

/// Makes a wire track from ATRAC3 frames (the data chunk of an ATRAC3 WAV file). It fails with
/// invalid_argument for no data or for the pcm wire format.
[[nodiscard]] Result<WireTrack> make_atrac3_track(WireFormat wire, std::span<const u8> frames);

/// The size of the header of the bulk stream.
inline constexpr usize bulk_header_size = 24;

/// The encryption of the bulk stream: one DES-CBC chain over all the audio, with the data key.
class BulkStream {
public:
    /// Makes a stream for audio_length bytes of padded audio. data_key is the key of the audio, iv the
    /// start of the chain, and kek wraps the data key in the header.
    BulkStream(u64 audio_length, const DesBlock& kek, const DesBlock& data_key, const DesBlock& iv) noexcept;

    /// Gives the header: the audio length, the wrapped data key and the IV.
    [[nodiscard]] std::array<u8, bulk_header_size> header() const noexcept;

    /// Encrypts the next part of the audio in place. The size must be a multiple of 8. The chain
    /// continues from the last call.
    void encrypt(std::span<u8> audio) noexcept;

private:
    u64 audio_length_;
    DesBlock wrapped_key_;
    DesBlock first_iv_;
    DesBlock chain_;
    Des data_key_;
};

/// The options of a download.
struct DownloadOptions {
    s32 settle_ms{200};             ///< The wait before sub-command 28 and before the bulk data.
    usize transfer_size{0x100000};  ///< The most bytes of one bulk transfer. A multiple of 8.
    u16 product_id{0};              ///< The USB product id of the device. It selects the EKB.
    /// Fills a span with random bytes, for the nonce and the data key. Empty: std::random_device.
    std::function<void(std::span<u8>)> random;
};

/// Sends a track to a NetMD device in one secure session: the key exchange, the bulk data, the title
/// and the commit. It gives the receipt of the new track. It fails with the error of the first step
/// that fails, and it ends the secure session in all cases.
[[nodiscard]] Result<TrackReceipt> download_track(NetmdDevice& device, const DownloadKeys& keys, const WireTrack& track,
                                                  std::string_view title, const DownloadOptions& options = {});

}  // namespace dc::minidisc

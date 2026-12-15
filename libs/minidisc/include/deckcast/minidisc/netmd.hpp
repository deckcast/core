// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// NetMD: the USB protocol of Sony MiniDisc recorders. This header has the device list, the USB
/// control transport, the command frames and a device class for titles, track data, editing and
/// playback. The secure commands that send audio to the device are in netmd_download.hpp. See
/// dub/clean-room/minidisc-format.md, sections 3 to 7.
///
/// Use a NetmdDevice from one thread at a time. A USB transfer can wait for some seconds, so do not
/// use it on the audio thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/minidisc/layout.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::minidisc {

/// The USB vendor id of Sony.
inline constexpr u16 sony_vendor_id = 0x054C;

/// A NetMD device model.
struct NetmdModel {
    u16 vendor_id{0};      ///< The USB vendor id.
    u16 product_id{0};     ///< The USB product id.
    const char* name{""};  ///< The model name, for example "MZ-N707".
};

/// Gives the NetMD models that DeckCast knows.
[[nodiscard]] std::span<const NetmdModel> netmd_models() noexcept;

/// Gives the model of a USB device, or nullptr when it is not a known NetMD device.
[[nodiscard]] const NetmdModel* find_netmd_model(u16 vendor_id, u16 product_id) noexcept;

/// The USB control requests of NetMD.
namespace netmd_request {
inline constexpr u8 type_out = 0x41;  ///< bmRequestType: host to device, vendor, interface.
inline constexpr u8 type_in = 0xC1;   ///< bmRequestType: device to host, vendor, interface.
inline constexpr u8 send = 0x80;      ///< Send a command frame.
inline constexpr u8 poll = 0x01;      ///< Read the 4-byte status: busy flag, ready flag and reply length.
inline constexpr u8 read = 0x81;      ///< Read the reply frame.
}  // namespace netmd_request

/// The USB control endpoint of one device. The platform code (libusb, WinUSB or IOKit) implements it,
/// and the tests use an emulated device.
class UsbControl {
public:
    /// Releases the endpoint.
    virtual ~UsbControl() = default;

    /// Sends a control transfer from the host to the device. It fails with io when the transfer fails.
    [[nodiscard]] virtual Result<void> control_out(u8 request_type, u8 request, u16 value, u16 index,
                                                   std::span<const u8> data) = 0;

    /// Reads a control transfer from the device, with at most length bytes. It fails with io when the
    /// transfer fails.
    [[nodiscard]] virtual Result<std::vector<u8>> control_in(u8 request_type, u8 request, u16 value, u16 index,
                                                             usize length) = 0;

    /// Waits for a time before the next poll. The emulated device of the tests returns at once.
    virtual void wait_ms(s32 milliseconds) = 0;

    /// Sends data on a USB bulk OUT endpoint. The NetMD download uses endpoint 0x02. An endpoint that
    /// has no bulk transfers keeps this default, which fails with unsupported.
    [[nodiscard]] virtual Result<void> bulk_out(u8 endpoint, std::span<const u8> data) {
        (void)endpoint;
        (void)data;
        return fail(ErrorCode::unsupported, "This USB endpoint has no bulk transfers.");
    }
};

/// The USB bulk OUT endpoint of the NetMD download.
inline constexpr u8 netmd_bulk_out_endpoint = 0x02;

/// The ctype byte of an AV/C command.
enum class Ctype : u8 {
    control = 0x00,           ///< Do an action.
    status = 0x01,            ///< Read a state.
    specific_inquiry = 0x02,  ///< Ask if the device can do this command.
    notify = 0x03,            ///< Ask for a reply when a state changes.
    general_inquiry = 0x04,   ///< Ask if the device knows the opcode.
};

/// The response code of an AV/C reply.
enum class Response : u8 {
    not_implemented = 0x08,  ///< The device does not know the command.
    accepted = 0x09,         ///< The device did the command.
    rejected = 0x0A,         ///< The device knows the command and refused it.
    in_transition = 0x0B,    ///< The state is changing.
    stable = 0x0C,           ///< The reply to a status or inquiry command.
    changed = 0x0D,          ///< The state changed (notify).
    interim = 0x0F,          ///< The final reply comes later.
};

/// The subunit byte of the MiniDisc subunit.
inline constexpr u8 minidisc_subunit = 0x18;

/// The descriptor ids of NetMD.
namespace descriptor {
inline constexpr u16 track_list = 0x1000;         ///< The list of tracks.
inline constexpr u16 track_list_count = 0x1001;   ///< The list of tracks, form that gives the count.
inline constexpr u16 disc_title = 0x1801;         ///< The half-width disc title.
inline constexpr u16 track_titles = 0x1802;       ///< The half-width track titles.
inline constexpr u16 track_titles_full = 0x1803;  ///< The full-width track titles (not confirmed).
inline constexpr u16 status = 0x8000;             ///< The status of the device and the disc.
}  // namespace descriptor

/// The actions of open_descriptor_frame().
enum class DescriptorAction : u8 {
    close = 0x00,       ///< Close the descriptor.
    open_read = 0x01,   ///< Open the descriptor for reading.
    open_write = 0x03,  ///< Open the descriptor for writing.
};

/// The play modes of the PLAY command.
enum class PlayMode : u8 {
    play = 0x75,          ///< Play forward.
    pause = 0x7D,         ///< Pause.
    fast_forward = 0x39,  ///< Fast forward.
    rewind = 0x49,        ///< Fast reverse.
};

/// Makes a frame: ctype, the MiniDisc subunit, the opcode and the operands.
[[nodiscard]] std::vector<u8> make_frame(Ctype ctype, u8 opcode, std::span<const u8> operands);

/// Makes the frame that opens or closes a descriptor.
[[nodiscard]] std::vector<u8> open_descriptor_frame(u16 descriptor_id, DescriptorAction action);

/// Makes the frame that reads a title. track starts at 0; use 0 for the disc title. length and offset
/// select a part of a long title (0 and 0 for the first read).
[[nodiscard]] std::vector<u8> read_title_frame(u16 descriptor_id, s32 track, u16 length = 0, u16 offset = 0);

/// Makes the frame that writes a title. old_length is the length of the title on the disc now.
[[nodiscard]] std::vector<u8> write_title_frame(u16 descriptor_id, s32 track, std::string_view title, u16 old_length);

/// Makes the frame that reads the track count.
[[nodiscard]] std::vector<u8> track_count_frame();

/// Makes the frame that reads the length of a track. track starts at 0.
[[nodiscard]] std::vector<u8> track_length_frame(s32 track);

/// Makes the frame that reads the encoding (bit rate and channels) of a track. track starts at 0.
[[nodiscard]] std::vector<u8> track_encoding_frame(s32 track);

/// Makes the frame that reads the free, used and total space of the disc.
[[nodiscard]] std::vector<u8> disc_capacity_frame();

/// Makes the frame that erases a track. track starts at 0.
[[nodiscard]] std::vector<u8> erase_track_frame(s32 track);

/// Makes the frame that erases all tracks of the disc.
[[nodiscard]] std::vector<u8> erase_disc_frame();

/// Makes the frame that moves a track to a new position. Both numbers start at 0.
[[nodiscard]] std::vector<u8> move_track_frame(s32 from, s32 to);

/// Makes the frame that joins track first and the track after it. first starts at 0.
[[nodiscard]] std::vector<u8> join_tracks_frame(s32 first);

/// Makes the frame of a PLAY command.
[[nodiscard]] std::vector<u8> play_frame(PlayMode mode);

/// Makes the frame of a STOP command.
[[nodiscard]] std::vector<u8> stop_frame();

/// Makes the frame that moves the play position to the start of a track. track starts at 0.
[[nodiscard]] std::vector<u8> go_to_track_frame(s32 track);

/// Makes the frame of an EJECT command.
[[nodiscard]] std::vector<u8> eject_frame();

/// A time on a MiniDisc: hours, minutes, seconds and sound frames (512 samples).
struct NetmdTime {
    s32 hours{0};    ///< 0 to 99.
    s32 minutes{0};  ///< 0 to 59.
    s32 seconds{0};  ///< 0 to 59.
    s32 frames{0};   ///< Sound frames of 512 samples. 0 to 86.

    /// Gives the time in samples of each channel at 44100 Hz.
    [[nodiscard]] constexpr s64 samples() const noexcept {
        return ((static_cast<s64>(hours) * 60 + minutes) * 60 + seconds) * sample_rate +
               static_cast<s64>(frames) * samples_per_unit;
    }
};

/// Reads a time from 4 BCD bytes: hours, minutes, seconds and frames.
[[nodiscard]] NetmdTime parse_bcd_time(std::span<const u8, 4> bytes) noexcept;

/// The encoding of a track on the disc.
struct TrackEncoding {
    Mode mode{Mode::sp_stereo};  ///< The recording mode.
    u8 raw_encoding{0};          ///< The encoding byte of the reply (0x90 SP, 0x92 LP2, 0x93 LP4).
    u8 raw_channels{0};          ///< The channel byte of the reply (0 stereo, 1 mono).
};

/// The space on the disc.
struct DiscCapacity {
    NetmdTime recorded;   ///< The time of the recorded tracks.
    NetmdTime total;      ///< The total time of the disc.
    NetmdTime available;  ///< The free time (SP stereo).
};

/// The time-out and the poll interval of the exchange of a command.
struct NetmdOptions {
    s32 poll_interval_ms{10};  ///< The wait between two polls.
    s32 timeout_ms{10000};     ///< The longest wait for a reply. Some commands (erase) are slow.
};

/// A NetMD device on a USB control endpoint.
class NetmdDevice {
public:
    /// Makes a device on an open control endpoint. The endpoint must stay open while the device is used.
    explicit NetmdDevice(UsbControl& usb, NetmdOptions options = {});

    /// Sends a command frame and gives the final reply frame. It discards an old reply first, and it
    /// waits through INTERIM replies. It fails with io on a USB failure or a time-out, with unsupported
    /// for NOT IMPLEMENTED, with conflict for REJECTED, and with parse for a reply to another opcode.
    [[nodiscard]] Result<std::vector<u8>> exchange(std::span<const u8> frame);

    /// Sends a command frame and gives the first reply, also when it is INTERIM. Use finish() for the
    /// final reply after an INTERIM reply. The errors are the same as for exchange().
    [[nodiscard]] Result<std::vector<u8>> begin(std::span<const u8> frame);

    /// Waits for the final reply to the frame that begin() sent. The errors are the same as for
    /// exchange().
    [[nodiscard]] Result<std::vector<u8>> finish(std::span<const u8> frame);

    /// Sends data on the bulk OUT endpoint of the download (0x02).
    [[nodiscard]] Result<void> send_bulk(std::span<const u8> data);

    /// Polls the device. It gives the reply length, or 0 when no reply is ready.
    [[nodiscard]] Result<usize> poll();

    /// Waits for a time. Some devices need a wait between the steps of a download.
    void wait(s32 milliseconds);

    /// Reads the disc title text (with the group text). Use parse_disc_title() for the groups.
    [[nodiscard]] Result<std::string> disc_title();

    /// Writes the disc title text (with the group text). The text must be half-width.
    [[nodiscard]] Result<void> set_disc_title(std::string_view text);

    /// Reads the number of tracks.
    [[nodiscard]] Result<s32> track_count();

    /// Reads the half-width title of a track. track starts at 0.
    [[nodiscard]] Result<std::string> track_title(s32 track);

    /// Writes the half-width title of a track. track starts at 0. The text must be half-width.
    [[nodiscard]] Result<void> set_track_title(s32 track, std::string_view title);

    /// Reads the length of a track. track starts at 0.
    [[nodiscard]] Result<NetmdTime> track_length(s32 track);

    /// Reads the encoding of a track. track starts at 0.
    [[nodiscard]] Result<TrackEncoding> track_encoding(s32 track);

    /// Erases a track. track starts at 0.
    [[nodiscard]] Result<void> erase_track(s32 track);

    /// Moves a track. Both numbers start at 0.
    [[nodiscard]] Result<void> move_track(s32 from, s32 to);

    /// Plays, pauses, winds or rewinds.
    [[nodiscard]] Result<void> play(PlayMode mode = PlayMode::play);

    /// Stops playback or recording.
    [[nodiscard]] Result<void> stop();

    /// Moves the play position to the start of a track. track starts at 0.
    [[nodiscard]] Result<void> go_to_track(s32 track);

private:
    /// Reads a title in one or more parts.
    [[nodiscard]] Result<std::string> read_title(u16 descriptor_id, s32 track);

    /// Writes a title: reads the old length, opens the descriptor for writing, writes and closes.
    [[nodiscard]] Result<void> write_title(u16 descriptor_id, s32 track, std::string_view title);

    /// Sends a command that needs no data from the reply.
    [[nodiscard]] Result<void> command(std::span<const u8> frame);

    /// Discards an old reply and sends a frame.
    [[nodiscard]] Result<void> send(std::span<const u8> frame);

    /// Waits for the reply to frame. With stop_at_interim, it gives an INTERIM reply too.
    [[nodiscard]] Result<std::vector<u8>> receive(std::span<const u8> frame, bool stop_at_interim);

    UsbControl& usb_;
    NetmdOptions options_;
};

}  // namespace dc::minidisc

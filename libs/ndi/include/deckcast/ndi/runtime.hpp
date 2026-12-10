// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The NDI runtime: senders, finders and receivers of NDI audio, video and metadata.
/// dc_ndi loads the NDI runtime library when the program runs. Core contains no NDI binary.
/// NDI® is a registered trademark of Vizrt NDI AB.

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/result.hpp>

namespace dc::ndi {

/// The timecode value that tells NDI to make the timecode from the clock.
inline constexpr std::int64_t synthesize_timecode = std::numeric_limits<std::int64_t>::max();

/// An NDI source on the network.
struct Source {
    std::string name;  ///< The full name, for example "STUDIO (DeckCast Program)".
    std::string url;   ///< The address. It can be empty.
};

/// The pixel layout of a video frame.
enum class PixelFormat {
    bgra,   ///< Bytes B, G, R, A. The alpha is not premultiplied.
    bgrx,   ///< Bytes B, G, R and one unused byte.
    rgba,   ///< Bytes R, G, B, A.
    rgbx,   ///< Bytes R, G, B and one unused byte.
    uyvy,   ///< 4:2:2 YUV, 8 bits.
    uyva,   ///< 4:2:2 YUV, 8 bits, then a plane of alpha.
    other,  ///< A layout that dc_ndi does not convert.
};

/// One frame of video. The pixels belong to the caller (send) or to the receiver (capture).
struct VideoFrame {
    int width{0};                                ///< The width in pixels.
    int height{0};                               ///< The height in pixels.
    PixelFormat format{PixelFormat::bgra};       ///< The pixel layout.
    int frame_rate_n{30000};                     ///< The numerator of the frame rate.
    int frame_rate_d{1001};                      ///< The denominator of the frame rate.
    float aspect{0.0f};                          ///< The picture aspect ratio. 0 means width / height.
    bool progressive{true};                      ///< False for interlaced video.
    std::int64_t timecode{synthesize_timecode};  ///< The timecode in units of 100 ns.
    const std::uint8_t* data{nullptr};           ///< The first pixel of the top row.
    int stride{0};                               ///< The bytes from one row to the next.
};

/// One block of audio, with one plane of 32-bit floats for each channel.
struct AudioFrame {
    int sample_rate{48000};                      ///< The samples per second.
    int channels{2};                             ///< The number of channels.
    int samples{0};                              ///< The samples in each channel.
    std::int64_t timecode{synthesize_timecode};  ///< The timecode in units of 100 ns.
    const float* planar{nullptr};                ///< The first sample of channel 0.
    int channel_stride{0};                       ///< The floats from one channel plane to the next.
};

/// The tally state that the receivers report to a sender.
struct Tally {
    bool program{false};  ///< A receiver shows the source on program (on air).
    bool preview{false};  ///< A receiver shows the source on preview.
};

/// The data that a receiver asks for.
enum class Bandwidth {
    metadata_only,  ///< Only metadata.
    audio_only,     ///< Metadata and audio.
    lowest,         ///< Metadata, audio and video at a low resolution.
    highest,        ///< Metadata, audio and video at full resolution.
};

/// The pixel layout that a receiver gives.
enum class ReceiveColor {
    bgra,     ///< BGRA, or BGRX when the source has no alpha.
    rgba,     ///< RGBA, or RGBX when the source has no alpha.
    fastest,  ///< The layout that needs the least work. It can be UYVY.
};

/// The kind of item that a receiver captured.
enum class FrameKind {
    none,           ///< Nothing arrived before the timeout.
    video,          ///< A video frame.
    audio,          ///< An audio block.
    metadata,       ///< A metadata text.
    error,          ///< The connection failed.
    status_change,  ///< The settings of the source changed.
    source_change,  ///< The source changed its name or address.
};

/// The settings of a sender.
struct SenderOptions {
    std::string name;          ///< The name of the source. NDI adds the computer name.
    std::string groups;        ///< The groups, separated by commas. Empty means the default group.
    bool clock_video{true};    ///< send_video waits so that frames go at the frame rate.
    bool clock_audio{false};   ///< send_audio waits so that audio goes at the sample rate.
};

/// The settings of a finder.
struct FinderOptions {
    bool show_local{true};  ///< Also find the sources on this computer.
    std::string groups;     ///< The groups to look in. Empty means the default group.
    std::string extra_ips;  ///< Addresses to ask directly, separated by commas.
};

/// The settings of a receiver.
struct ReceiverOptions {
    Source source;                            ///< The source to connect to. An empty name waits for connect().
    std::string name;                         ///< The name of the receiver, for the sender's list.
    Bandwidth bandwidth{Bandwidth::highest};  ///< The data to ask for.
    ReceiveColor color{ReceiveColor::bgra};   ///< The pixel layout to give.
};

/// One item from Receiver::capture. The views stay valid until the next capture or release.
struct Capture {
    FrameKind kind{FrameKind::none};  ///< What arrived.
    VideoFrame video;                 ///< The video frame, when kind is video.
    AudioFrame audio;                 ///< The audio block, when kind is audio.
    std::string_view metadata;        ///< The metadata text, when kind is metadata.
};

/// Sends audio, video and metadata as one NDI source.
class Sender {
public:
    /// Stops the source.
    virtual ~Sender() = default;
    /// Sends one video frame. With clock_video, it waits for the frame time.
    virtual void send_video(const VideoFrame& frame) = 0;
    /// Sends one audio block. With clock_audio, it waits for the audio time.
    virtual void send_audio(const AudioFrame& frame) = 0;
    /// Sends a metadata text (XML) to the connected receivers.
    virtual void send_metadata(std::string_view xml, std::int64_t timecode = synthesize_timecode) = 0;
    /// Sets the metadata text (XML) that each new receiver gets when it connects.
    virtual void set_connection_metadata(std::string_view xml) = 0;
    /// Gives the number of connected receivers. It waits up to timeout_ms for one.
    [[nodiscard]] virtual int connections(std::uint32_t timeout_ms) = 0;
    /// Gives the tally state. It waits up to timeout_ms for a change.
    [[nodiscard]] virtual Tally tally(std::uint32_t timeout_ms) = 0;
};

/// Finds the NDI sources on the network.
class Finder {
public:
    /// Stops the search.
    virtual ~Finder() = default;
    /// Waits up to timeout_ms for a change in the list. Gives true when it changed.
    virtual bool wait(std::uint32_t timeout_ms) = 0;
    /// Gives the sources that are known now.
    [[nodiscard]] virtual std::vector<Source> sources() = 0;
};

/// Receives audio, video and metadata from one NDI source.
class Receiver {
public:
    /// Disconnects.
    virtual ~Receiver() = default;
    /// Connects to a source, or disconnects when the name is empty.
    virtual void connect(const Source& source) = 0;
    /// Waits up to timeout_ms for one item. It releases the item that the last call gave.
    [[nodiscard]] virtual Capture capture(std::uint32_t timeout_ms) = 0;
    /// Releases the item that the last capture gave.
    virtual void release() = 0;
    /// Sends a metadata text (XML) back to the source.
    virtual void send_metadata(std::string_view xml) = 0;
    /// Tells the source if this receiver shows it on program or preview.
    virtual void set_tally(Tally tally) = 0;
    /// Gives the number of connections to the source.
    [[nodiscard]] virtual int connections() = 0;
};

/// A loaded NDI runtime. It makes senders, finders and receivers.
class Runtime {
public:
    /// Frees the runtime object. The library stays loaded until the process ends.
    virtual ~Runtime() = default;
    /// Gives the version text of the runtime.
    [[nodiscard]] virtual std::string version() const = 0;
    /// Makes a sender.
    [[nodiscard]] virtual Result<std::unique_ptr<Sender>> make_sender(const SenderOptions& options) = 0;
    /// Makes a finder.
    [[nodiscard]] virtual Result<std::unique_ptr<Finder>> make_finder(const FinderOptions& options) = 0;
    /// Makes a receiver.
    [[nodiscard]] virtual Result<std::unique_ptr<Receiver>> make_receiver(const ReceiverOptions& options) = 0;
};

/// Gives the library paths that load_runtime tries when it gets no path, in order.
/// The folder in the NDI_RUNTIME_DIR_V6 environment variable comes first.
[[nodiscard]] std::vector<std::filesystem::path> runtime_candidates();

/// Loads the NDI runtime library and starts NDI. An empty path tries runtime_candidates().
/// Gives not_found when no library loads, and unsupported when the CPU cannot run NDI.
[[nodiscard]] Result<std::shared_ptr<Runtime>> load_runtime(const std::filesystem::path& library = {});

}  // namespace dc::ndi

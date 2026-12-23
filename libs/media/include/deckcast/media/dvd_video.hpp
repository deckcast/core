// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The encode of DVD-Video titles with FFmpeg (Dub milestone 7, step 5). DvdStreamWriter writes an MPEG-2 program
/// stream that the DVD-Video authoring can cut into VOB files: MPEG-2 video at 720×480 (NTSC, 29.97 frames a
/// second) or 720×576 (PAL, 25 frames a second) with a 4:3 or 16:9 display shape, and AC-3 audio at 48 kHz in
/// stereo, in 2048-byte packs. encode_dvd_title() makes one title from video clips and pictures: it decodes each
/// clip, scales its frames into the frame with black bars so that the picture keeps its shape, changes the frame
/// rate, shows each picture for its time with a crossfade into the next picture, and uses the sound of the clips or
/// the music of the title. All times are 90 kHz ticks, as in deckcast/dvd. The settings follow the DVD-Video limits:
/// at most 9.8 Mbit/s for video and audio together, and a GOP of at most 18 frames (NTSC) or 15 frames (PAL).
/// The same encode makes the streams of Video CDs and Super Video CDs: see VideoDisc.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::media {

/// The 90 kHz clock of DVD-Video times.
inline constexpr s64 kDvdTicksPerSecond = 90000;

/// The TV system of a DVD.
enum class TvSystem {
    ntsc,  ///< 720×480, 30000/1001 frames a second.
    pal,   ///< 720×576, 25 frames a second.
};

/// Gives the frame width of the TV system: 720.
[[nodiscard]] constexpr u32 dvd_frame_width(TvSystem /*system*/) noexcept {
    return 720;
}

/// Gives the frame height of the TV system: 480 or 576.
[[nodiscard]] constexpr u32 dvd_frame_height(TvSystem system) noexcept {
    return system == TvSystem::ntsc ? 480 : 576;
}

/// Gives the time of one frame in 90 kHz ticks: 3003 (NTSC) or 3600 (PAL).
[[nodiscard]] constexpr s64 dvd_frame_ticks(TvSystem system) noexcept {
    return system == TvSystem::ntsc ? 3003 : 3600;
}

/// The disc that a stream is for.
enum class VideoDisc {
    dvd,             ///< DVD-Video: MPEG-2 at 720×480 or 720×576 and AC-3 at 48 kHz, in packs of 2048 bytes.
    video_cd,        ///< Video CD: MPEG-1 at 352×240 or 352×288 and MPEG layer 2 at 44.1 kHz, in packs of 2324 bytes.
    super_video_cd,  ///< Super Video CD: MPEG-2 at 480×480 or 480×576 and MPEG layer 2 at 44.1 kHz.
};

/// The settings of a DVD-Video stream, or of a stream for another disc (see disc_video_format()).
struct DvdVideoFormat {
    TvSystem system{TvSystem::ntsc};  ///< The TV system.
    bool widescreen{false};           ///< 16:9 in place of 4:3. A Video CD does not have it.
    u32 video_kbps{6000};             ///< The average video rate in kbit/s. DVD: 1000 to 9000. Video CD: 1150 only.
                                      ///< Super Video CD: 500 to 2600.
    u32 audio_kbps{192};              ///< The audio rate in kbit/s. DVD: 96 to 448. Video CD: 224. Super Video CD: 64
                                      ///< to 384.
    VideoDisc disc{VideoDisc::dvd};   ///< The disc.
};

/// Gives the usual format of a disc: its rates and its size.
[[nodiscard]] DvdVideoFormat disc_video_format(VideoDisc disc, TvSystem system) noexcept;

/// The size of a video frame in pixels.
struct FrameSize {
    u32 width{0};   ///< The width.
    u32 height{0};  ///< The height.
    /// Compares both fields.
    friend bool operator==(const FrameSize&, const FrameSize&) = default;
};

/// Gives the frame size of a format.
[[nodiscard]] FrameSize disc_frame_size(const DvdVideoFormat& format) noexcept;

/// Gives the audio sample rate of a disc: 48000 (DVD) or 44100 Hz.
[[nodiscard]] u32 disc_audio_rate(VideoDisc disc) noexcept;

/// A picture in RGB: 3 bytes for each pixel, rows from the top, no padding.
struct RgbFrame {
    u32 width{0};            ///< The width in pixels.
    u32 height{0};           ///< The height in pixels.
    std::vector<u8> pixels;  ///< width × height × 3 bytes.
    /// Tells if the size and the bytes agree.
    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 && pixels.size() == static_cast<usize>(width) * height * 3;
    }
};

/// A place in the DVD frame, in storage pixels.
struct FrameArea {
    u32 x{0};       ///< The left edge.
    u32 y{0};       ///< The top edge.
    u32 width{0};   ///< The width.
    u32 height{0};  ///< The height.
    /// Compares all fields.
    friend bool operator==(const FrameArea&, const FrameArea&) = default;
};

/// Gives the place of a picture with square pixels in the DVD frame: the largest area with the shape of the picture
/// on the TV (4:3 or 16:9), in the middle, with black bars above and below (letterbox) or on the sides (pillarbox).
/// The sizes are even, because the video stores colour at half the size.
[[nodiscard]] FrameArea fit_picture(u32 picture_width, u32 picture_height, TvSystem system, bool widescreen) noexcept;

/// The same for the frame of a format.
[[nodiscard]] FrameArea fit_picture(u32 picture_width, u32 picture_height, const DvdVideoFormat& format) noexcept;

/// Writes an MPEG program stream for DVD-Video or for another disc.
class DvdStreamWriter {
public:
    /// Opens the file and the encoders. It replaces a file that exists.
    [[nodiscard]] static Result<std::unique_ptr<DvdStreamWriter>> create(const std::filesystem::path& file,
                                                                         const DvdVideoFormat& format);
    /// Closes the file. A writer that did not finish leaves a stream without its end.
    ~DvdStreamWriter();
    DvdStreamWriter(const DvdStreamWriter&) = delete;
    DvdStreamWriter& operator=(const DvdStreamWriter&) = delete;

    /// Writes the next frame. A picture of another size is scaled into the frame with fit_picture(). A picture of the
    /// frame size is used as it is (it has the pixel shape of the DVD frame).
    [[nodiscard]] Result<void> write_frame(const RgbFrame& frame);
    /// Writes stereo audio at disc_audio_rate(): interleaved samples, left then right, from -1 to 1.
    [[nodiscard]] Result<void> write_audio(std::span<const f32> stereo);
    /// Writes the frames and the audio that wait in the encoders, then the end of the stream. The audio is padded
    /// with silence to the length of the video.
    [[nodiscard]] Result<void> finish();

    /// Gives the number of frames written.
    [[nodiscard]] s64 frames() const noexcept;
    /// Gives the length of the written video in 90 kHz ticks.
    [[nodiscard]] s64 duration() const noexcept;
    /// Gives the format.
    [[nodiscard]] const DvdVideoFormat& format() const noexcept;

private:
    struct Impl;
    /// Keeps the state. Use create().
    explicit DvdStreamWriter(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

/// One part of a title.
struct DvdClip {
    /// What the clip is.
    enum class Kind {
        video,                   ///< A video file. Its sound plays unless the title has music.
        picture,                 ///< A picture file, shown for a time.
    } kind{Kind::video};         ///< The kind.
    std::filesystem::path path;  ///< The file.
    s64 in{0};                   ///< Video: the start in the file in ticks.
    s64 out{0};                  ///< Video: the end in the file in ticks (0: the end of the file).
    s64 duration{0};             ///< Picture: the time on the screen in ticks (0: the slide time of the title).
};

/// What a title is made of.
struct DvdTitleSource {
    std::vector<DvdClip> clips;              ///< The parts in order.
    std::filesystem::path music;             ///< Music in place of the sound of the clips, or empty.
    s64 slide_time{5 * kDvdTicksPerSecond};  ///< The time of a picture without its own duration.
    s64 crossfade{kDvdTicksPerSecond};       ///< The crossfade from a picture into the next picture.
};

/// The result of a title encode.
struct DvdEncodeReport {
    s64 frames{0};                 ///< The frames written.
    s64 duration{0};               ///< The length in ticks.
    std::vector<s64> clip_starts;  ///< The time of the first frame of each clip, in ticks.
};

/// Gets the progress of an encode: the ticks done and the ticks in all (0 when not known yet).
using DvdEncodeProgress = std::function<void(s64 done, s64 total)>;

/// Encodes a title into an MPEG-2 program stream. cancel stops the encode with ErrorCode::conflict ("The encode was
/// stopped").
[[nodiscard]] Result<DvdEncodeReport> encode_dvd_title(const DvdTitleSource& source, const std::filesystem::path& file,
                                                       const DvdVideoFormat& format,
                                                       const DvdEncodeProgress& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

/// A picture with see-through parts: 4 bytes for each pixel (red, green, blue, alpha), alpha not multiplied into the
/// colour. Alpha 0 lets the frame under it through, and 255 covers it.
struct RgbaFrame {
    u32 width{0};            ///< The width in pixels.
    u32 height{0};           ///< The height in pixels.
    std::vector<u8> pixels;  ///< The pixels, row by row.
    /// Tells if the size and the pixel count agree and the frame is not empty.
    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 && pixels.size() == static_cast<usize>(width) * height * 4;
    }
};

/// Makes a see-through picture from two paints of the same picture: one on black and one on white. Where the two
/// paints differ, the picture lets the background through: alpha = 255 - (white - black), and the colour is the
/// black paint divided by alpha. Fails when the sizes are not the same or a paint is not valid.
[[nodiscard]] Result<RgbaFrame> overlay_from_mattes(const RgbFrame& on_black, const RgbFrame& on_white);

/// Lays a see-through picture over a frame. An overlay of another size is scaled to the frame with the nearest
/// pixel.
void lay_over(RgbFrame& frame, const RgbaFrame& overlay);

/// A video in a part of a menu, for example the picture of a scene button. It plays from its start time, and from
/// the start time again at the end of the file.
struct DvdMenuVideo {
    std::filesystem::path file;  ///< The video file.
    s64 start{0};                ///< The time in the file where it starts, in ticks.
    f64 left{0.0};               ///< The left side, from 0 to 1 of the frame width.
    f64 top{0.0};                ///< The top side, from 0 to 1 of the frame height.
    f64 right{1.0};              ///< The right side, from 0 to 1 of the frame width.
    f64 bottom{1.0};             ///< The bottom side, from 0 to 1 of the frame height.
};

/// What a menu video is made of: a still picture, or a video that loops under the page, the videos in parts of the
/// page (under the page), and the music.
struct DvdMenuSource {
    std::filesystem::path video;       ///< A video that loops for the length, or empty for the still picture.
    RgbFrame still;                    ///< The picture when there is no video (any size: it is fitted into the frame).
    std::vector<DvdMenuVideo> videos;  ///< The videos in parts of the frame, over the background, under the page.
    RgbaFrame overlay;                 ///< The page that goes over each frame, or empty.
    std::filesystem::path music;       ///< The music (it plays once from the start), or empty for silence.
    s64 length{0};                     ///< The length in ticks. A length shorter than one frame gives one frame.
};

/// Encodes a menu into an MPEG-2 program stream: on each frame the still picture or the background video, then the
/// videos in their parts, then the overlay. Each video starts again at its end. The music or silence plays for the
/// length. cancel stops the encode with
/// ErrorCode::conflict ("The encode was stopped").
[[nodiscard]] Result<DvdEncodeReport> encode_dvd_menu(const DvdMenuSource& source, const std::filesystem::path& file,
                                                      const DvdVideoFormat& format,
                                                      const DvdEncodeProgress& progress = {},
                                                      const std::atomic<bool>* cancel = nullptr);

/// Encodes one picture as the video of a still: a sequence header, a group header, one I-picture and the end code, as
/// an elementary stream. size is the size of the still, and the picture is fitted into it. The codec is MPEG-1 for a
/// Video CD and MPEG-2 for the other discs. The quality is the best one that gives at most max_bytes.
[[nodiscard]] Result<std::vector<u8>> encode_disc_still(const RgbFrame& picture, FrameSize size,
                                                        const DvdVideoFormat& format, usize max_bytes);

/// What read_video_frames() reads: the frame rate, the size and the most frames.
struct VideoFrameRequest {
    f64 fps{12.0};        ///< The frames in a second.
    u32 width{320};       ///< The width of each frame.
    u32 height{240};      ///< The height of each frame.
    u32 max_frames{720};  ///< The most frames (720 at 12 fps: 60 s).
    s64 start{0};         ///< The time in the video of the first frame, in ticks.
};

/// Reads the frames of a video at a frame rate for a small view, from the start time of the request: each frame is
/// scaled to cover the size and the parts outside are cut off (the middle stays). The editor of a menu loops them.
/// cancel stops the read with ErrorCode::conflict.
[[nodiscard]] Result<std::vector<RgbFrame>> read_video_frames(const std::filesystem::path& file,
                                                              const VideoFrameRequest& request = {},
                                                              const std::atomic<bool>* cancel = nullptr);

/// What probe_video() finds in a video file.
struct VideoInfo {
    std::string container;    ///< The FFmpeg container name, for example "mpeg" or "mov,mp4,m4a,3gp,3g2,mj2".
    std::string codec;        ///< The FFmpeg name of the video codec, for example "mpeg2video".
    u32 width{0};             ///< The width in pixels.
    u32 height{0};            ///< The height in pixels.
    f64 frame_rate{0.0};      ///< The frames in a second.
    f64 display_aspect{0.0};  ///< The shape on the screen: width / height with the pixel shape.
    s64 duration{0};          ///< The length in 90 kHz ticks, or 0 when the file does not give it.
    std::string audio_codec;  ///< The FFmpeg name of the audio codec, or empty when there is no sound.
    u32 audio_rate{0};        ///< The sample rate of the sound.
    u16 audio_channels{0};    ///< The channels of the sound.
};

/// Reads the facts of the best video stream and the best audio stream of a file.
[[nodiscard]] Result<VideoInfo> probe_video(const std::filesystem::path& file);

/// Reads one picture file (PNG, JPEG, BMP, TIFF and the other formats that FFmpeg reads) into RGB.
[[nodiscard]] Result<RgbFrame> read_picture(const std::filesystem::path& file);

}  // namespace dc::media

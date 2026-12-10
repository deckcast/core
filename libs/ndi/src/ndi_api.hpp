// SPDX-License-Identifier: MIT
// The declarations in this file follow the NDI SDK headers, which have this licence:
//
// Copyright (C) 2023-2026 Vizrt NDI AB. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
// associated documentation files(the "Software"), to deal in the Software without restriction, including
// without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the
// following conditions :
//
// The above copyright notice and this permission notice shall be included in all copies or substantial
// portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT
// LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO
// EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR
// THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#pragma once

/// @file
/// The part of the NDI C API that dc_ndi uses: the types, and the functions as pointers.
/// dc_ndi finds the functions in the runtime library when the program runs.

#include <cstdint>
#include <limits>

namespace dc::ndi::api {

/// Makes a FourCC code from four characters.
constexpr std::uint32_t fourcc(char a, char b, char c, char d) noexcept {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 8) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 16) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d)) << 24);
}

/// NDIlib_frame_type_e.
enum FrameType : std::int32_t {
    frame_none = 0,
    frame_video = 1,
    frame_audio = 2,
    frame_metadata = 3,
    frame_error = 4,
    frame_status_change = 100,
    frame_source_change = 101,
    frame_type_max = 0x7fffffff,
};

/// NDIlib_FourCC_video_type_e.
enum VideoFourCC : std::uint32_t {
    video_uyvy = fourcc('U', 'Y', 'V', 'Y'),
    video_uyva = fourcc('U', 'Y', 'V', 'A'),
    video_bgra = fourcc('B', 'G', 'R', 'A'),
    video_bgrx = fourcc('B', 'G', 'R', 'X'),
    video_rgba = fourcc('R', 'G', 'B', 'A'),
    video_rgbx = fourcc('R', 'G', 'B', 'X'),
    video_fourcc_max = 0x7fffffff,
};

/// NDIlib_FourCC_audio_type_e.
enum AudioFourCC : std::uint32_t {
    audio_fltp = fourcc('F', 'L', 'T', 'p'),
    audio_fourcc_max = 0x7fffffff,
};

/// NDIlib_frame_format_type_e.
enum FrameFormat : std::int32_t {
    format_interleaved = 0,
    format_progressive = 1,
    format_field_0 = 2,
    format_field_1 = 3,
    format_max = 0x7fffffff,
};

/// NDIlib_recv_bandwidth_e.
enum RecvBandwidth : std::int32_t {
    bandwidth_metadata_only = -10,
    bandwidth_audio_only = 10,
    bandwidth_lowest = 0,
    bandwidth_highest = 100,
    bandwidth_max = 0x7fffffff,
};

/// NDIlib_recv_color_format_e.
enum RecvColor : std::int32_t {
    color_bgrx_bgra = 0,
    color_uyvy_bgra = 1,
    color_rgbx_rgba = 2,
    color_uyvy_rgba = 3,
    color_fastest = 100,
    color_best = 101,
    color_max = 0x7fffffff,
};

/// NDIlib_send_timecode_synthesize.
inline constexpr std::int64_t timecode_synthesize = std::numeric_limits<std::int64_t>::max();

/// NDIlib_source_t.
struct SourceT {
    const char* p_ndi_name{nullptr};
    const char* p_url_address{nullptr};
};

/// NDIlib_video_frame_v2_t.
struct VideoFrameV2 {
    int xres{0};
    int yres{0};
    VideoFourCC fourcc{video_uyvy};
    int frame_rate_n{30000};
    int frame_rate_d{1001};
    float picture_aspect_ratio{0.0f};
    FrameFormat frame_format_type{format_progressive};
    std::int64_t timecode{timecode_synthesize};
    std::uint8_t* p_data{nullptr};
    int line_stride_in_bytes{0};
    const char* p_metadata{nullptr};
    std::int64_t timestamp{0};
};

/// NDIlib_audio_frame_v3_t.
struct AudioFrameV3 {
    int sample_rate{48000};
    int no_channels{2};
    int no_samples{0};
    std::int64_t timecode{timecode_synthesize};
    AudioFourCC fourcc{audio_fltp};
    std::uint8_t* p_data{nullptr};
    int channel_stride_in_bytes{0};
    const char* p_metadata{nullptr};
    std::int64_t timestamp{0};
};

/// NDIlib_metadata_frame_t.
struct MetadataFrame {
    int length{0};
    std::int64_t timecode{timecode_synthesize};
    char* p_data{nullptr};
};

/// NDIlib_tally_t.
struct TallyT {
    bool on_program{false};
    bool on_preview{false};
};

/// NDIlib_send_create_t.
struct SendCreate {
    const char* p_ndi_name{nullptr};
    const char* p_groups{nullptr};
    bool clock_video{true};
    bool clock_audio{true};
};

/// NDIlib_find_create_t.
struct FindCreate {
    bool show_local_sources{true};
    const char* p_groups{nullptr};
    const char* p_extra_ips{nullptr};
};

/// NDIlib_recv_create_v3_t.
struct RecvCreateV3 {
    SourceT source_to_connect_to{};
    RecvColor color_format{color_uyvy_bgra};
    RecvBandwidth bandwidth{bandwidth_highest};
    bool allow_video_fields{true};
    const char* p_ndi_recv_name{nullptr};
};

/// An opaque instance pointer of the runtime.
using Instance = void*;

/// The functions of the runtime that dc_ndi uses.
struct Functions {
    bool (*initialize)(){nullptr};
    const char* (*version)(){nullptr};
    bool (*is_supported_cpu)(){nullptr};
    Instance (*send_create)(const SendCreate*){nullptr};
    void (*send_destroy)(Instance){nullptr};
    void (*send_send_video_v2)(Instance, const VideoFrameV2*){nullptr};
    void (*send_send_audio_v3)(Instance, const AudioFrameV3*){nullptr};
    void (*send_send_metadata)(Instance, const MetadataFrame*){nullptr};
    bool (*send_get_tally)(Instance, TallyT*, std::uint32_t){nullptr};
    int (*send_get_no_connections)(Instance, std::uint32_t){nullptr};
    void (*send_clear_connection_metadata)(Instance){nullptr};
    void (*send_add_connection_metadata)(Instance, const MetadataFrame*){nullptr};
    Instance (*find_create_v2)(const FindCreate*){nullptr};
    void (*find_destroy)(Instance){nullptr};
    const SourceT* (*find_get_current_sources)(Instance, std::uint32_t*){nullptr};
    bool (*find_wait_for_sources)(Instance, std::uint32_t){nullptr};
    Instance (*recv_create_v3)(const RecvCreateV3*){nullptr};
    void (*recv_destroy)(Instance){nullptr};
    void (*recv_connect)(Instance, const SourceT*){nullptr};
    FrameType (*recv_capture_v3)(Instance, VideoFrameV2*, AudioFrameV3*, MetadataFrame*, std::uint32_t){nullptr};
    void (*recv_free_video_v2)(Instance, const VideoFrameV2*){nullptr};
    void (*recv_free_audio_v3)(Instance, const AudioFrameV3*){nullptr};
    void (*recv_free_metadata)(Instance, const MetadataFrame*){nullptr};
    bool (*recv_send_metadata)(Instance, const MetadataFrame*){nullptr};
    bool (*recv_set_tally)(Instance, const TallyT*){nullptr};
    int (*recv_get_no_connections)(Instance){nullptr};
};

static_assert(sizeof(VideoFourCC) == 4 && sizeof(FrameType) == 4 && sizeof(RecvColor) == 4);

}  // namespace dc::ndi::api

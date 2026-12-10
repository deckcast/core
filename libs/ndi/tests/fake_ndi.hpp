// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A fake NDI runtime for the tests. Its C functions record the calls in one global state.

#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "ndi_api.hpp"

namespace dc::ndi::fake {

/// An item that the fake receiver gives from capture.
struct Item {
    api::FrameType type{api::frame_none};  ///< The kind of item.
    api::VideoFrameV2 video{};             ///< The video frame.
    api::AudioFrameV3 audio{};             ///< The audio block.
    std::string metadata;                  ///< The metadata text.
};

/// What the fake functions saw, and what they give.
struct State {
    bool create_fails{false};                            ///< The create functions give nullptr.
    std::string send_name;                               ///< The name of the last sender.
    std::string send_groups;                             ///< The groups of the last sender.
    bool clock_video{false};                             ///< The clock_video of the last sender.
    bool clock_audio{true};                              ///< The clock_audio of the last sender.
    int senders{0};                                      ///< Live senders.
    int finders{0};                                      ///< Live finders.
    int receivers{0};                                    ///< Live receivers.
    std::vector<api::VideoFrameV2> videos;               ///< The video frames sent.
    std::vector<std::vector<std::uint8_t>> video_bytes;  ///< The first row of each video frame sent.
    std::vector<api::AudioFrameV3> audios;               ///< The audio blocks sent.
    std::vector<std::vector<float>> audio_samples;       ///< The samples of each audio block sent, plane by plane.
    std::vector<std::string> metadata_sent;              ///< The metadata texts sent.
    std::vector<int> metadata_lengths;                   ///< The length field of each metadata text sent.
    std::vector<std::string> connection_metadata;        ///< The connection metadata now.
    int connections{0};                                  ///< The value of get_no_connections.
    api::TallyT tally{};                                 ///< The tally that the sender gives.
    std::vector<std::string> source_names;               ///< The sources that the finder gives.
    std::vector<std::string> source_urls;                ///< The addresses of the sources.
    std::vector<api::SourceT> source_list;               ///< The list that the finder gives.
    api::RecvCreateV3 recv_create{};                     ///< The settings of the last receiver.
    std::string recv_source;                             ///< The source of the last receiver or connect.
    std::string recv_name;                               ///< The name of the last receiver.
    std::deque<Item> items;                              ///< The items that capture gives, in order.
    Item current;                                        ///< The item that capture gave last.
    int frees{0};                                        ///< Calls of the free functions.
    int free_errors{0};                                  ///< Free calls for an item that was not given.
    api::TallyT recv_tally{};                            ///< The tally that the receiver set.
    std::vector<std::string> recv_metadata;              ///< The metadata that the receiver sent.
};

/// Gives the global state.
inline State& state() {
    static State s;
    return s;
}

/// Clears the global state.
inline void reset() {
    state() = State{};
}

/// A non-null handle.
inline api::Instance handle() {
    static int value = 0;
    return &value;
}

/// Fakes NDIlib_initialize.
inline bool initialize() {
    return true;
}
/// Fakes NDIlib_version.
inline const char* version() {
    return "NDI SDK FAKE 6.0";
}
/// Fakes NDIlib_is_supported_CPU.
inline bool is_supported_cpu() {
    return true;
}

/// Fakes NDIlib_send_create.
inline api::Instance send_create(const api::SendCreate* create) {
    State& s = state();
    if (s.create_fails) {
        return nullptr;
    }
    s.send_name = create->p_ndi_name != nullptr ? create->p_ndi_name : "";
    s.send_groups = create->p_groups != nullptr ? create->p_groups : "";
    s.clock_video = create->clock_video;
    s.clock_audio = create->clock_audio;
    ++s.senders;
    return handle();
}
/// Fakes NDIlib_send_destroy.
inline void send_destroy(api::Instance) {
    --state().senders;
}
/// Fakes NDIlib_send_send_video_v2. It keeps the first row of bytes.
inline void send_video(api::Instance, const api::VideoFrameV2* frame) {
    State& s = state();
    s.videos.push_back(*frame);
    const int bytes = frame->line_stride_in_bytes;
    s.video_bytes.emplace_back(frame->p_data, frame->p_data + bytes);
}
/// Fakes NDIlib_send_send_audio_v3. It keeps all the samples.
inline void send_audio(api::Instance, const api::AudioFrameV3* frame) {
    State& s = state();
    s.audios.push_back(*frame);
    std::vector<float> samples;
    const int stride = frame->channel_stride_in_bytes / static_cast<int>(sizeof(float));
    const auto* data = reinterpret_cast<const float*>(frame->p_data);
    for (int c = 0; c < frame->no_channels; ++c) {
        samples.insert(samples.end(), data + c * stride, data + c * stride + frame->no_samples);
    }
    s.audio_samples.push_back(std::move(samples));
}
/// Fakes NDIlib_send_send_metadata.
inline void send_metadata(api::Instance, const api::MetadataFrame* frame) {
    state().metadata_sent.emplace_back(frame->p_data);
    state().metadata_lengths.push_back(frame->length);
}
/// Fakes NDIlib_send_get_tally.
inline bool send_get_tally(api::Instance, api::TallyT* tally, std::uint32_t) {
    *tally = state().tally;
    return true;
}
/// Fakes NDIlib_send_get_no_connections.
inline int send_get_no_connections(api::Instance, std::uint32_t) {
    return state().connections;
}
/// Fakes NDIlib_send_clear_connection_metadata.
inline void send_clear_connection_metadata(api::Instance) {
    state().connection_metadata.clear();
}
/// Fakes NDIlib_send_add_connection_metadata.
inline void send_add_connection_metadata(api::Instance, const api::MetadataFrame* frame) {
    state().connection_metadata.emplace_back(frame->p_data);
}

/// Fakes NDIlib_find_create_v2.
inline api::Instance find_create(const api::FindCreate*) {
    if (state().create_fails) {
        return nullptr;
    }
    ++state().finders;
    return handle();
}
/// Fakes NDIlib_find_destroy.
inline void find_destroy(api::Instance) {
    --state().finders;
}
/// Fakes NDIlib_find_get_current_sources.
inline const api::SourceT* find_sources(api::Instance, std::uint32_t* count) {
    State& s = state();
    s.source_list.clear();
    for (std::size_t i = 0; i < s.source_names.size(); ++i) {
        s.source_list.push_back(api::SourceT{s.source_names[i].c_str(), s.source_urls[i].c_str()});
    }
    *count = static_cast<std::uint32_t>(s.source_list.size());
    return s.source_list.data();
}
/// Fakes NDIlib_find_wait_for_sources.
inline bool find_wait(api::Instance, std::uint32_t) {
    return !state().source_names.empty();
}

/// Fakes NDIlib_recv_create_v3.
inline api::Instance recv_create(const api::RecvCreateV3* create) {
    State& s = state();
    if (s.create_fails) {
        return nullptr;
    }
    s.recv_create = *create;
    s.recv_source = create->source_to_connect_to.p_ndi_name != nullptr ? create->source_to_connect_to.p_ndi_name : "";
    s.recv_name = create->p_ndi_recv_name != nullptr ? create->p_ndi_recv_name : "";
    s.recv_create.source_to_connect_to = {};
    s.recv_create.p_ndi_recv_name = nullptr;
    ++s.receivers;
    return handle();
}
/// Fakes NDIlib_recv_destroy.
inline void recv_destroy(api::Instance) {
    --state().receivers;
}
/// Fakes NDIlib_recv_connect.
inline void recv_connect(api::Instance, const api::SourceT* source) {
    state().recv_source = source != nullptr && source->p_ndi_name != nullptr ? source->p_ndi_name : "";
}
/// Fakes NDIlib_recv_capture_v3. It gives the next item, or none.
inline api::FrameType recv_capture(api::Instance, api::VideoFrameV2* video, api::AudioFrameV3* audio,
                                   api::MetadataFrame* metadata, std::uint32_t) {
    State& s = state();
    if (s.items.empty()) {
        return api::frame_none;
    }
    s.current = std::move(s.items.front());
    s.items.pop_front();
    switch (s.current.type) {
        case api::frame_video: *video = s.current.video; break;
        case api::frame_audio: *audio = s.current.audio; break;
        case api::frame_metadata:
            metadata->p_data = s.current.metadata.data();
            metadata->length = static_cast<int>(s.current.metadata.size()) + 1;
            break;
        default: break;
    }
    return s.current.type;
}
/// Fakes NDIlib_recv_free_video_v2.
inline void recv_free_video(api::Instance, const api::VideoFrameV2* frame) {
    ++state().frees;
    if (frame->p_data != state().current.video.p_data) {
        ++state().free_errors;
    }
}
/// Fakes NDIlib_recv_free_audio_v3.
inline void recv_free_audio(api::Instance, const api::AudioFrameV3* frame) {
    ++state().frees;
    if (frame->p_data != state().current.audio.p_data) {
        ++state().free_errors;
    }
}
/// Fakes NDIlib_recv_free_metadata.
inline void recv_free_metadata(api::Instance, const api::MetadataFrame* frame) {
    ++state().frees;
    if (frame->p_data != state().current.metadata.data()) {
        ++state().free_errors;
    }
}
/// Fakes NDIlib_recv_send_metadata.
inline bool recv_send_metadata(api::Instance, const api::MetadataFrame* frame) {
    state().recv_metadata.emplace_back(frame->p_data);
    return true;
}
/// Fakes NDIlib_recv_set_tally.
inline bool recv_set_tally(api::Instance, const api::TallyT* tally) {
    state().recv_tally = *tally;
    return true;
}
/// Fakes NDIlib_recv_get_no_connections.
inline int recv_get_no_connections(api::Instance) {
    return state().connections;
}

/// Gives the table of fake functions.
inline const api::Functions& functions() {
    static const api::Functions table = [] {
        api::Functions f;
        f.initialize = initialize;
        f.version = version;
        f.is_supported_cpu = is_supported_cpu;
        f.send_create = send_create;
        f.send_destroy = send_destroy;
        f.send_send_video_v2 = send_video;
        f.send_send_audio_v3 = send_audio;
        f.send_send_metadata = send_metadata;
        f.send_get_tally = send_get_tally;
        f.send_get_no_connections = send_get_no_connections;
        f.send_clear_connection_metadata = send_clear_connection_metadata;
        f.send_add_connection_metadata = send_add_connection_metadata;
        f.find_create_v2 = find_create;
        f.find_destroy = find_destroy;
        f.find_get_current_sources = find_sources;
        f.find_wait_for_sources = find_wait;
        f.recv_create_v3 = recv_create;
        f.recv_destroy = recv_destroy;
        f.recv_connect = recv_connect;
        f.recv_capture_v3 = recv_capture;
        f.recv_free_video_v2 = recv_free_video;
        f.recv_free_audio_v3 = recv_free_audio;
        f.recv_free_metadata = recv_free_metadata;
        f.recv_send_metadata = recv_send_metadata;
        f.recv_set_tally = recv_set_tally;
        f.recv_get_no_connections = recv_get_no_connections;
        return f;
    }();
    return table;
}

}  // namespace dc::ndi::fake

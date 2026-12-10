// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <cstdlib>
#include <cstring>
#include <deckcast/ndi/runtime.hpp>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "ndi_api.hpp"
#include "runtime_impl.hpp"

namespace dc::ndi {

namespace {

/// Converts a pixel layout to the FourCC of NDI. Gives false for a layout that NDI cannot send.
bool to_fourcc(PixelFormat format, api::VideoFourCC& fourcc) noexcept {
    switch (format) {
        case PixelFormat::bgra: fourcc = api::video_bgra; return true;
        case PixelFormat::bgrx: fourcc = api::video_bgrx; return true;
        case PixelFormat::rgba: fourcc = api::video_rgba; return true;
        case PixelFormat::rgbx: fourcc = api::video_rgbx; return true;
        case PixelFormat::uyvy: fourcc = api::video_uyvy; return true;
        case PixelFormat::uyva: fourcc = api::video_uyva; return true;
        case PixelFormat::other: return false;
    }
    return false;
}

/// Converts the FourCC of NDI to a pixel layout.
PixelFormat from_fourcc(api::VideoFourCC fourcc) noexcept {
    switch (fourcc) {
        case api::video_bgra: return PixelFormat::bgra;
        case api::video_bgrx: return PixelFormat::bgrx;
        case api::video_rgba: return PixelFormat::rgba;
        case api::video_rgbx: return PixelFormat::rgbx;
        case api::video_uyvy: return PixelFormat::uyvy;
        case api::video_uyva: return PixelFormat::uyva;
        default: return PixelFormat::other;
    }
}

/// Converts a frame kind of NDI.
FrameKind from_frame_type(api::FrameType type) noexcept {
    switch (type) {
        case api::frame_video: return FrameKind::video;
        case api::frame_audio: return FrameKind::audio;
        case api::frame_metadata: return FrameKind::metadata;
        case api::frame_error: return FrameKind::error;
        case api::frame_status_change: return FrameKind::status_change;
        case api::frame_source_change: return FrameKind::source_change;
        default: return FrameKind::none;
    }
}

/// Converts a bandwidth setting.
api::RecvBandwidth to_bandwidth(Bandwidth bandwidth) noexcept {
    switch (bandwidth) {
        case Bandwidth::metadata_only: return api::bandwidth_metadata_only;
        case Bandwidth::audio_only: return api::bandwidth_audio_only;
        case Bandwidth::lowest: return api::bandwidth_lowest;
        case Bandwidth::highest: return api::bandwidth_highest;
    }
    return api::bandwidth_highest;
}

/// Converts a receive color setting.
api::RecvColor to_color(ReceiveColor color) noexcept {
    switch (color) {
        case ReceiveColor::bgra: return api::color_bgrx_bgra;
        case ReceiveColor::rgba: return api::color_rgbx_rgba;
        case ReceiveColor::fastest: return api::color_fastest;
    }
    return api::color_bgrx_bgra;
}

/// Gives the text as a C string, or nullptr when it is empty.
const char* c_or_null(const std::string& text) noexcept {
    return text.empty() ? nullptr : text.c_str();
}

/// Gives the bytes in one pixel of a layout that NDI packs, or 0 for a planar layout.
int bytes_per_pixel(PixelFormat format) noexcept {
    switch (format) {
        case PixelFormat::bgra:
        case PixelFormat::bgrx:
        case PixelFormat::rgba:
        case PixelFormat::rgbx: return 4;
        case PixelFormat::uyvy: return 2;
        default: return 0;
    }
}

/// A sender that calls the NDI functions.
class ApiSender final : public Sender {
public:
    /// Takes the functions and the instance.
    ApiSender(const api::Functions& functions, api::Instance instance) : f_(functions), instance_(instance) {}

    /// Destroys the NDI instance.
    ~ApiSender() override { f_.send_destroy(instance_); }

    ApiSender(const ApiSender&) = delete;
    ApiSender& operator=(const ApiSender&) = delete;

    /// Sends one video frame. A frame with a layout that NDI cannot send is ignored.
    void send_video(const VideoFrame& frame) override {
        api::VideoFrameV2 out;
        if (frame.data == nullptr || frame.width <= 0 || frame.height <= 0 || !to_fourcc(frame.format, out.fourcc)) {
            return;
        }
        out.xres = frame.width;
        out.yres = frame.height;
        out.frame_rate_n = frame.frame_rate_n;
        out.frame_rate_d = frame.frame_rate_d;
        out.picture_aspect_ratio = frame.aspect;
        out.frame_format_type = frame.progressive ? api::format_progressive : api::format_interleaved;
        out.timecode = frame.timecode;
        // NDI does not change the pixels; its declaration is not const.
        out.p_data = const_cast<std::uint8_t*>(frame.data);
        out.line_stride_in_bytes = frame.stride != 0 ? frame.stride : frame.width * bytes_per_pixel(frame.format);
        f_.send_send_video_v2(instance_, &out);
    }

    /// Sends one audio block.
    void send_audio(const AudioFrame& frame) override {
        if (frame.planar == nullptr || frame.samples <= 0 || frame.channels <= 0) {
            return;
        }
        api::AudioFrameV3 out;
        out.sample_rate = frame.sample_rate;
        out.no_channels = frame.channels;
        out.no_samples = frame.samples;
        out.timecode = frame.timecode;
        out.fourcc = api::audio_fltp;
        // NDI does not change the samples; its declaration is not const.
        out.p_data = reinterpret_cast<std::uint8_t*>(const_cast<float*>(frame.planar));
        const int stride = frame.channel_stride != 0 ? frame.channel_stride : frame.samples;
        out.channel_stride_in_bytes = stride * static_cast<int>(sizeof(float));
        f_.send_send_audio_v3(instance_, &out);
    }

    /// Sends a metadata text.
    void send_metadata(std::string_view xml, std::int64_t timecode) override {
        text_.assign(xml);
        api::MetadataFrame out;
        out.length = static_cast<int>(text_.size()) + 1;
        out.timecode = timecode;
        out.p_data = text_.data();
        f_.send_send_metadata(instance_, &out);
    }

    /// Replaces the connection metadata.
    void set_connection_metadata(std::string_view xml) override {
        f_.send_clear_connection_metadata(instance_);
        if (xml.empty()) {
            return;
        }
        text_.assign(xml);
        api::MetadataFrame out;
        out.length = static_cast<int>(text_.size()) + 1;
        out.p_data = text_.data();
        f_.send_add_connection_metadata(instance_, &out);
    }

    /// Gives the number of connected receivers.
    int connections(std::uint32_t timeout_ms) override { return f_.send_get_no_connections(instance_, timeout_ms); }

    /// Gives the tally state.
    Tally tally(std::uint32_t timeout_ms) override {
        api::TallyT tally;
        f_.send_get_tally(instance_, &tally, timeout_ms);
        return Tally{tally.on_program, tally.on_preview};
    }

private:
    const api::Functions& f_;
    api::Instance instance_;
    std::string text_;
};

/// A finder that calls the NDI functions.
class ApiFinder final : public Finder {
public:
    /// Takes the functions and the instance.
    ApiFinder(const api::Functions& functions, api::Instance instance) : f_(functions), instance_(instance) {}

    /// Destroys the NDI instance.
    ~ApiFinder() override { f_.find_destroy(instance_); }

    ApiFinder(const ApiFinder&) = delete;
    ApiFinder& operator=(const ApiFinder&) = delete;

    /// Waits for a change in the list.
    bool wait(std::uint32_t timeout_ms) override { return f_.find_wait_for_sources(instance_, timeout_ms); }

    /// Copies the current list.
    std::vector<Source> sources() override {
        std::uint32_t count = 0;
        const api::SourceT* list = f_.find_get_current_sources(instance_, &count);
        std::vector<Source> out;
        if (list == nullptr) {
            return out;
        }
        out.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            Source source;
            source.name = list[i].p_ndi_name != nullptr ? list[i].p_ndi_name : "";
            source.url = list[i].p_url_address != nullptr ? list[i].p_url_address : "";
            out.push_back(std::move(source));
        }
        return out;
    }

private:
    const api::Functions& f_;
    api::Instance instance_;
};

/// A receiver that calls the NDI functions.
class ApiReceiver final : public Receiver {
public:
    /// Takes the functions and the instance.
    ApiReceiver(const api::Functions& functions, api::Instance instance) : f_(functions), instance_(instance) {}

    /// Releases the last item and destroys the NDI instance.
    ~ApiReceiver() override {
        release();
        f_.recv_destroy(instance_);
    }

    ApiReceiver(const ApiReceiver&) = delete;
    ApiReceiver& operator=(const ApiReceiver&) = delete;

    /// Connects to a source, or disconnects.
    void connect(const Source& source) override {
        if (source.name.empty()) {
            f_.recv_connect(instance_, nullptr);
            return;
        }
        api::SourceT out{source.name.c_str(), c_or_null(source.url)};
        f_.recv_connect(instance_, &out);
    }

    /// Captures one item.
    Capture capture(std::uint32_t timeout_ms) override {
        release();
        Capture out;
        const api::FrameType type = f_.recv_capture_v3(instance_, &video_, &audio_, &metadata_, timeout_ms);
        out.kind = from_frame_type(type);
        held_ = out.kind;
        switch (out.kind) {
            case FrameKind::video:
                out.video.width = video_.xres;
                out.video.height = video_.yres;
                out.video.format = from_fourcc(video_.fourcc);
                out.video.frame_rate_n = video_.frame_rate_n;
                out.video.frame_rate_d = video_.frame_rate_d;
                out.video.aspect = video_.picture_aspect_ratio;
                out.video.progressive = video_.frame_format_type == api::format_progressive;
                out.video.timecode = video_.timecode;
                out.video.data = video_.p_data;
                out.video.stride = video_.line_stride_in_bytes;
                break;
            case FrameKind::audio:
                out.audio.sample_rate = audio_.sample_rate;
                out.audio.channels = audio_.no_channels;
                out.audio.samples = audio_.no_samples;
                out.audio.timecode = audio_.timecode;
                out.audio.planar = reinterpret_cast<const float*>(audio_.p_data);
                out.audio.channel_stride = audio_.channel_stride_in_bytes / static_cast<int>(sizeof(float));
                break;
            case FrameKind::metadata:
                if (metadata_.p_data != nullptr) {
                    out.metadata = std::string_view(metadata_.p_data);
                }
                break;
            default: held_ = FrameKind::none; break;
        }
        return out;
    }

    /// Frees the last item.
    void release() override {
        switch (held_) {
            case FrameKind::video: f_.recv_free_video_v2(instance_, &video_); break;
            case FrameKind::audio: f_.recv_free_audio_v3(instance_, &audio_); break;
            case FrameKind::metadata: f_.recv_free_metadata(instance_, &metadata_); break;
            default: break;
        }
        held_ = FrameKind::none;
    }

    /// Sends a metadata text to the source.
    void send_metadata(std::string_view xml) override {
        text_.assign(xml);
        api::MetadataFrame out;
        out.length = static_cast<int>(text_.size()) + 1;
        out.p_data = text_.data();
        f_.recv_send_metadata(instance_, &out);
    }

    /// Sets the tally state.
    void set_tally(Tally tally) override {
        const api::TallyT out{tally.program, tally.preview};
        f_.recv_set_tally(instance_, &out);
    }

    /// Gives the number of connections.
    int connections() override { return f_.recv_get_no_connections(instance_); }

private:
    const api::Functions& f_;
    api::Instance instance_;
    api::VideoFrameV2 video_{};
    api::AudioFrameV3 audio_{};
    api::MetadataFrame metadata_{};
    FrameKind held_{FrameKind::none};
    std::string text_;
};

/// A runtime that calls the NDI functions.
class ApiRuntime final : public Runtime {
public:
    /// Takes the functions.
    explicit ApiRuntime(const api::Functions& functions) : f_(functions) {}

    /// Gives the version text.
    std::string version() const override {
        const char* text = f_.version != nullptr ? f_.version() : nullptr;
        return text != nullptr ? text : "";
    }

    /// Makes a sender.
    Result<std::unique_ptr<Sender>> make_sender(const SenderOptions& options) override {
        if (options.name.empty()) {
            return Error{ErrorCode::invalid_argument, "An NDI sender needs a name."};
        }
        api::SendCreate create;
        create.p_ndi_name = options.name.c_str();
        create.p_groups = c_or_null(options.groups);
        create.clock_video = options.clock_video;
        create.clock_audio = options.clock_audio;
        api::Instance instance = f_.send_create(&create);
        if (instance == nullptr) {
            return Error{ErrorCode::io, "NDI could not make the sender \"" + options.name + "\"."};
        }
        return std::unique_ptr<Sender>(new ApiSender(f_, instance));
    }

    /// Makes a finder.
    Result<std::unique_ptr<Finder>> make_finder(const FinderOptions& options) override {
        api::FindCreate create;
        create.show_local_sources = options.show_local;
        create.p_groups = c_or_null(options.groups);
        create.p_extra_ips = c_or_null(options.extra_ips);
        api::Instance instance = f_.find_create_v2(&create);
        if (instance == nullptr) {
            return Error{ErrorCode::io, "NDI could not start a search for sources."};
        }
        return std::unique_ptr<Finder>(new ApiFinder(f_, instance));
    }

    /// Makes a receiver.
    Result<std::unique_ptr<Receiver>> make_receiver(const ReceiverOptions& options) override {
        api::RecvCreateV3 create;
        if (!options.source.name.empty()) {
            create.source_to_connect_to.p_ndi_name = options.source.name.c_str();
            create.source_to_connect_to.p_url_address = c_or_null(options.source.url);
        }
        create.color_format = to_color(options.color);
        create.bandwidth = to_bandwidth(options.bandwidth);
        create.allow_video_fields = false;
        create.p_ndi_recv_name = c_or_null(options.name);
        api::Instance instance = f_.recv_create_v3(&create);
        if (instance == nullptr) {
            return Error{ErrorCode::io, "NDI could not make a receiver."};
        }
        return std::unique_ptr<Receiver>(new ApiReceiver(f_, instance));
    }

private:
    const api::Functions& f_;
};

/// Opens a shared library. Gives nullptr when it cannot be opened.
void* open_library(const std::filesystem::path& path) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(LoadLibraryW(path.c_str()));
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

/// Finds a function in a shared library and stores its address. Gives false when it is missing.
template <typename Function>
bool find_function(void* library, const char* name, Function& function) {
#if defined(_WIN32)
    const FARPROC address = GetProcAddress(static_cast<HMODULE>(library), name);
#else
    void* address = dlsym(library, name);
#endif
    if (address == nullptr) {
        return false;
    }
    static_assert(sizeof(function) == sizeof(address));
    std::memcpy(&function, &address, sizeof(function));
    return true;
}

/// Finds all the functions that dc_ndi uses. Gives the name of the first missing one, or nullptr.
const char* find_functions(void* library, api::Functions& f) {
    struct Entry {
        const char* name;
        bool found;
    };
    const Entry entries[] = {
        {"NDIlib_initialize", find_function(library, "NDIlib_initialize", f.initialize)},
        {"NDIlib_version", find_function(library, "NDIlib_version", f.version)},
        {"NDIlib_is_supported_CPU", find_function(library, "NDIlib_is_supported_CPU", f.is_supported_cpu)},
        {"NDIlib_send_create", find_function(library, "NDIlib_send_create", f.send_create)},
        {"NDIlib_send_destroy", find_function(library, "NDIlib_send_destroy", f.send_destroy)},
        {"NDIlib_send_send_video_v2", find_function(library, "NDIlib_send_send_video_v2", f.send_send_video_v2)},
        {"NDIlib_send_send_audio_v3", find_function(library, "NDIlib_send_send_audio_v3", f.send_send_audio_v3)},
        {"NDIlib_send_send_metadata", find_function(library, "NDIlib_send_send_metadata", f.send_send_metadata)},
        {"NDIlib_send_get_tally", find_function(library, "NDIlib_send_get_tally", f.send_get_tally)},
        {"NDIlib_send_get_no_connections",
         find_function(library, "NDIlib_send_get_no_connections", f.send_get_no_connections)},
        {"NDIlib_send_clear_connection_metadata",
         find_function(library, "NDIlib_send_clear_connection_metadata", f.send_clear_connection_metadata)},
        {"NDIlib_send_add_connection_metadata",
         find_function(library, "NDIlib_send_add_connection_metadata", f.send_add_connection_metadata)},
        {"NDIlib_find_create_v2", find_function(library, "NDIlib_find_create_v2", f.find_create_v2)},
        {"NDIlib_find_destroy", find_function(library, "NDIlib_find_destroy", f.find_destroy)},
        {"NDIlib_find_get_current_sources",
         find_function(library, "NDIlib_find_get_current_sources", f.find_get_current_sources)},
        {"NDIlib_find_wait_for_sources",
         find_function(library, "NDIlib_find_wait_for_sources", f.find_wait_for_sources)},
        {"NDIlib_recv_create_v3", find_function(library, "NDIlib_recv_create_v3", f.recv_create_v3)},
        {"NDIlib_recv_destroy", find_function(library, "NDIlib_recv_destroy", f.recv_destroy)},
        {"NDIlib_recv_connect", find_function(library, "NDIlib_recv_connect", f.recv_connect)},
        {"NDIlib_recv_capture_v3", find_function(library, "NDIlib_recv_capture_v3", f.recv_capture_v3)},
        {"NDIlib_recv_free_video_v2", find_function(library, "NDIlib_recv_free_video_v2", f.recv_free_video_v2)},
        {"NDIlib_recv_free_audio_v3", find_function(library, "NDIlib_recv_free_audio_v3", f.recv_free_audio_v3)},
        {"NDIlib_recv_free_metadata", find_function(library, "NDIlib_recv_free_metadata", f.recv_free_metadata)},
        {"NDIlib_recv_send_metadata", find_function(library, "NDIlib_recv_send_metadata", f.recv_send_metadata)},
        {"NDIlib_recv_set_tally", find_function(library, "NDIlib_recv_set_tally", f.recv_set_tally)},
        {"NDIlib_recv_get_no_connections",
         find_function(library, "NDIlib_recv_get_no_connections", f.recv_get_no_connections)},
    };
    for (const Entry& entry : entries) {
        if (!entry.found) {
            return entry.name;
        }
    }
    return nullptr;
}

/// Gives the file name of the runtime library on this platform.
std::filesystem::path library_name() {
#if defined(_WIN32) && defined(_WIN64)
    return "Processing.NDI.Lib.x64.dll";
#elif defined(_WIN32)
    return "Processing.NDI.Lib.x86.dll";
#elif defined(__APPLE__)
    return "libndi.dylib";
#else
    return "libndi.so.6";
#endif
}

/// Reads an environment variable. Gives an empty text when it is not set.
std::string environment(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}

}  // namespace

namespace detail {

/// Makes a Runtime that calls the functions in the table.
std::shared_ptr<Runtime> make_runtime(const api::Functions& functions) {
    return std::make_shared<ApiRuntime>(functions);
}

}  // namespace detail

/// Gives the library paths to try, in order.
std::vector<std::filesystem::path> runtime_candidates() {
    std::vector<std::filesystem::path> out;
    const std::string folder = environment("NDI_RUNTIME_DIR_V6");
    if (!folder.empty()) {
        out.push_back(std::filesystem::path(folder) / library_name());
    }
#if defined(__APPLE__)
    out.emplace_back("/Library/NDI SDK for Apple/lib/macOS/libndi.dylib");
    out.emplace_back("/usr/local/lib/libndi.dylib");
#endif
    out.push_back(library_name());
#if defined(__linux__)
    out.emplace_back("libndi.so");
#endif
    return out;
}

/// Loads the runtime library one time for each path and starts NDI.
Result<std::shared_ptr<Runtime>> load_runtime(const std::filesystem::path& library) {
    struct Loaded {
        std::filesystem::path path;
        api::Functions functions;
    };
    static std::mutex mutex;
    static std::vector<std::unique_ptr<Loaded>> loaded;
    const std::lock_guard lock(mutex);

    const std::vector<std::filesystem::path> paths =
        library.empty() ? runtime_candidates() : std::vector<std::filesystem::path>{library};
    for (const std::filesystem::path& path : paths) {
        for (const std::unique_ptr<Loaded>& item : loaded) {
            if (item->path == path) {
                return detail::make_runtime(item->functions);
            }
        }
    }
    for (const std::filesystem::path& path : paths) {
        void* handle = open_library(path);
        if (handle == nullptr) {
            continue;
        }
        auto item = std::make_unique<Loaded>();
        item->path = path;
        if (const char* missing = find_functions(handle, item->functions); missing != nullptr) {
            return Error{ErrorCode::unsupported,
                         "The NDI runtime " + path.string() + " has no function " + missing + ". Install NDI 6."};
        }
        if (!item->functions.is_supported_cpu()) {
            return Error{ErrorCode::unsupported, "The CPU of this computer cannot run NDI."};
        }
        if (!item->functions.initialize()) {
            return Error{ErrorCode::io, "The NDI runtime did not start."};
        }
        // The library stays loaded until the process ends, because senders can outlive a Runtime.
        loaded.push_back(std::move(item));
        return detail::make_runtime(loaded.back()->functions);
    }
    return Error{ErrorCode::not_found,
                 "The NDI runtime is not installed. Install the NDI Runtime from https://ndi.video/tools/ or set "
                 "NDI_RUNTIME_DIR_V6."};
}

}  // namespace dc::ndi

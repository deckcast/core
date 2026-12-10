// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The MIDI back end of Windows: the multimedia API (winmm), midiIn and midiOut.

#include <deckcast/control/device.hpp>
#include <deckcast/control/midi.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// mmsystem.h needs the types of windows.h.
#include <mmsystem.h>

#include <array>
#include <atomic>
#include <mutex>
#include <vector>

namespace dc::control {

namespace {

/// The size of each buffer for system exclusive input.
constexpr DWORD sysex_buffer_bytes = 4096;

/// Gives a UTF-8 string from a UTF-16 string of the API.
std::string utf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

/// Gives the number of bytes of a short message from its status byte.
std::size_t short_size(std::uint8_t status) noexcept {
    if (status < 0xF0U) {
        const auto kind = status & 0xF0U;
        return kind == 0xC0U || kind == 0xD0U ? 2 : 3;
    }
    if (status == 0xF2U) {
        return 3;
    }
    if (status == 0xF1U || status == 0xF3U) {
        return 2;
    }
    return 1;
}

/// A midiIn handle with its system exclusive buffers.
class WinInput final : public MidiConnection {
public:
    /// Makes an input that is not open yet. Call start().
    explicit WinInput(MidiReceiver receiver) : receiver_(std::move(receiver)) {}

    /// Stops and closes the device, and releases the buffers.
    ~WinInput() override {
        if (handle_ != nullptr) {
            closing_ = true;
            ::midiInStop(handle_);
            ::midiInReset(handle_);
            for (auto& header : headers_) {
                ::midiInUnprepareHeader(handle_, &header, sizeof(MIDIHDR));
            }
            ::midiInClose(handle_);
        }
    }

    /// Copies are not permitted.
    WinInput(const WinInput&) = delete;
    /// Copies are not permitted.
    WinInput& operator=(const WinInput&) = delete;

    /// Opens device index, adds the buffers and starts the input.
    Result<void> start(UINT index) {
        if (::midiInOpen(&handle_, index, reinterpret_cast<DWORD_PTR>(&WinInput::callback),
                         reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
            handle_ = nullptr;
            return fail(ErrorCode::io, "Cannot open the MIDI input.");
        }
        for (std::size_t i = 0; i < headers_.size(); ++i) {
            buffers_[i].resize(sysex_buffer_bytes);
            headers_[i] = MIDIHDR{};
            headers_[i].lpData = reinterpret_cast<LPSTR>(buffers_[i].data());
            headers_[i].dwBufferLength = sysex_buffer_bytes;
            ::midiInPrepareHeader(handle_, &headers_[i], sizeof(MIDIHDR));
            ::midiInAddBuffer(handle_, &headers_[i], sizeof(MIDIHDR));
        }
        if (::midiInStart(handle_) != MMSYSERR_NOERROR) {
            return fail(ErrorCode::io, "Cannot start the MIDI input.");
        }
        return {};
    }

    /// Refuses to write to an input.
    Result<void> send(std::span<const std::uint8_t>) override {
        return fail(ErrorCode::unsupported, "A MIDI input port cannot send.");
    }

    /// Tells if the device was not closed by the system.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    /// Receives the messages of the device on a thread of the system.
    static void CALLBACK callback(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param1, DWORD_PTR) {
        auto* self = reinterpret_cast<WinInput*>(instance);
        if (message == MIM_DATA) {
            const auto packed = static_cast<DWORD>(param1);
            const std::array<std::uint8_t, 3> bytes = {static_cast<std::uint8_t>(packed & 0xFFU),
                                                       static_cast<std::uint8_t>((packed >> 8U) & 0xFFU),
                                                       static_cast<std::uint8_t>((packed >> 16U) & 0xFFU)};
            self->receiver_(std::span<const std::uint8_t>(bytes.data(), short_size(bytes[0])));
        } else if (message == MIM_LONGDATA) {
            auto* header = reinterpret_cast<MIDIHDR*>(param1);
            if (header->dwBytesRecorded > 0 && !self->closing_) {
                self->receiver_(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(header->lpData),
                                                              header->dwBytesRecorded));
            }
            if (!self->closing_) {
                ::midiInAddBuffer(self->handle_, header, sizeof(MIDIHDR));
            }
        } else if (message == MIM_CLOSE) {
            self->alive_ = false;
        }
    }

    MidiReceiver receiver_;
    HMIDIIN handle_{nullptr};
    std::array<std::vector<std::uint8_t>, 4> buffers_;
    std::array<MIDIHDR, 4> headers_{};
    std::atomic<bool> alive_{true};
    std::atomic<bool> closing_{false};
};

/// A midiOut handle.
class WinOutput final : public MidiConnection {
public:
    /// Uses an open handle. The connection owns it.
    explicit WinOutput(HMIDIOUT handle) : handle_(handle) {}

    /// Closes the device.
    ~WinOutput() override {
        ::midiOutReset(handle_);
        ::midiOutClose(handle_);
    }

    /// Copies are not permitted.
    WinOutput(const WinOutput&) = delete;
    /// Copies are not permitted.
    WinOutput& operator=(const WinOutput&) = delete;

    /// Sends each message: short messages with midiOutShortMsg, system exclusive data with
    /// midiOutLongMsg.
    Result<void> send(std::span<const std::uint8_t> bytes) override {
        std::lock_guard lock(mutex_);
        MidiParser parser(65536);
        Result<void> result;
        parser.feed(bytes, [&](const MidiMessage& message) {
            if (!result) {
                return;
            }
            if (message.type == MessageType::system_exclusive) {
                auto data = encode_sysex(parser.sysex());
                MIDIHDR header{};
                header.lpData = reinterpret_cast<LPSTR>(data.data());
                header.dwBufferLength = static_cast<DWORD>(data.size());
                if (::midiOutPrepareHeader(handle_, &header, sizeof(MIDIHDR)) != MMSYSERR_NOERROR ||
                    ::midiOutLongMsg(handle_, &header, sizeof(MIDIHDR)) != MMSYSERR_NOERROR) {
                    result = fail(ErrorCode::io, "A MIDI system exclusive write failed.");
                    alive_ = false;
                }
                while (::midiOutUnprepareHeader(handle_, &header, sizeof(MIDIHDR)) == MIDIERR_STILLPLAYING) {
                    ::Sleep(1);
                }
                return;
            }
            const auto e = encode(message);
            DWORD packed = 0;
            for (std::size_t i = 0; i < e.size; ++i) {
                packed |= static_cast<DWORD>(e.bytes[i]) << (8U * i);
            }
            if (::midiOutShortMsg(handle_, packed) != MMSYSERR_NOERROR) {
                result = fail(ErrorCode::io, "A MIDI write failed.");
                alive_ = false;
            }
        });
        return result;
    }

    /// Tells if the last write worked.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    HMIDIOUT handle_;
    std::mutex mutex_;
    std::atomic<bool> alive_{true};
};

/// The ports of the multimedia API. The identifier is the direction, the index and the name, because
/// the indexes change when a device is added or removed.
class WinMmBackend final : public MidiBackend {
public:
    /// Gives the input and output devices.
    Result<std::vector<MidiPort>> ports() override {
        std::vector<MidiPort> out;
        const UINT inputs = ::midiInGetNumDevs();
        for (UINT i = 0; i < inputs; ++i) {
            MIDIINCAPSW caps{};
            if (::midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                const auto name = utf8(caps.szPname);
                out.push_back({"winmm:in:" + std::to_string(i) + ":" + name, name, PortDirection::input});
            }
        }
        const UINT outputs = ::midiOutGetNumDevs();
        for (UINT i = 0; i < outputs; ++i) {
            MIDIOUTCAPSW caps{};
            if (::midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                const auto name = utf8(caps.szPname);
                out.push_back({"winmm:out:" + std::to_string(i) + ":" + name, name, PortDirection::output});
            }
        }
        return out;
    }

    /// Opens an input device and starts it.
    Result<std::unique_ptr<MidiConnection>> open_input(const MidiPort& port, MidiReceiver receiver) override {
        auto index = find(port, PortDirection::input);
        if (!index) {
            return index.error();
        }
        auto input = std::make_unique<WinInput>(std::move(receiver));
        if (auto ok = input->start(index.value()); !ok) {
            return ok.error();
        }
        return std::unique_ptr<MidiConnection>(std::move(input));
    }

    /// Opens an output device.
    Result<std::unique_ptr<MidiConnection>> open_output(const MidiPort& port) override {
        auto index = find(port, PortDirection::output);
        if (!index) {
            return index.error();
        }
        HMIDIOUT handle = nullptr;
        if (::midiOutOpen(&handle, index.value(), 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            return fail(ErrorCode::io, "Cannot open the MIDI output " + port.name + ".");
        }
        return std::unique_ptr<MidiConnection>(new WinOutput(handle));
    }

private:
    /// Gives the device index of a port now: the index of its identifier when the name is still
    /// the same there, else the first device with the name.
    Result<UINT> find(const MidiPort& port, PortDirection direction) {
        auto list = ports();
        if (!list) {
            return list.error();
        }
        for (const auto& p : list.value()) {
            if (p.direction == direction && p.id == port.id) {
                return static_cast<UINT>(std::stoul(p.id.substr(direction == PortDirection::input ? 9 : 10)));
            }
        }
        for (const auto& p : list.value()) {
            if (p.direction == direction && p.name == port.name) {
                return static_cast<UINT>(std::stoul(p.id.substr(direction == PortDirection::input ? 9 : 10)));
            }
        }
        return fail(ErrorCode::not_found, "The MIDI port " + port.name + " is not connected.");
    }
};

}  // namespace

/// Gives the back end of the multimedia API.
std::unique_ptr<MidiBackend> make_system_backend() {
    return std::make_unique<WinMmBackend>();
}

}  // namespace dc::control

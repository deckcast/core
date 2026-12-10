// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
// The MIDI back end of macOS: Core MIDI, with the packet list API of MIDI 1.0.

#include <deckcast/control/device.hpp>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

// The packet list functions (MIDIInputPortCreate, MIDISend) are deprecated in newer macOS
// versions, but they work on all supported versions and give MIDI 1.0 bytes.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace dc::control {

namespace {

/// Gives a property of a MIDI object as UTF-8 text, or empty text.
std::string string_property(MIDIObjectRef object, CFStringRef property) {
    CFStringRef value = nullptr;
    if (MIDIObjectGetStringProperty(object, property, &value) != noErr || value == nullptr) {
        return {};
    }
    std::string out;
    const CFIndex length = CFStringGetLength(value);
    const CFIndex size = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    std::vector<char> buffer(static_cast<std::size_t>(size));
    if (CFStringGetCString(value, buffer.data(), size, kCFStringEncodingUTF8)) {
        out = buffer.data();
    }
    CFRelease(value);
    return out;
}

/// Gives the unique identifier of a MIDI object, or 0.
SInt32 unique_id(MIDIObjectRef object) {
    SInt32 id = 0;
    MIDIObjectGetIntegerProperty(object, kMIDIPropertyUniqueID, &id);
    return id;
}

/// Gives the endpoint with a unique identifier in one direction, or 0.
MIDIEndpointRef find_endpoint(SInt32 id, PortDirection direction) {
    const bool input = direction == PortDirection::input;
    const ItemCount count = input ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i) {
        const MIDIEndpointRef endpoint = input ? MIDIGetSource(i) : MIDIGetDestination(i);
        if (endpoint != 0 && unique_id(endpoint) == id) {
            return endpoint;
        }
    }
    return 0;
}

/// Gives the unique identifier in a port identifier "coremidi:<id>", or 0.
SInt32 parse_id(const std::string& id) {
    constexpr std::string_view prefix = "coremidi:";
    if (id.rfind(prefix, 0) != 0) {
        return 0;
    }
    try {
        return static_cast<SInt32>(std::stol(id.substr(prefix.size())));
    } catch (...) {
        return 0;
    }
}

/// An input port of the client, connected to one source.
class MacInput final : public MidiConnection {
public:
    /// Makes an input that is not connected yet. Call start().
    MacInput(MIDIClientRef client, MidiReceiver receiver) : client_(client), receiver_(std::move(receiver)) {}

    /// Disconnects the source and disposes of the port.
    ~MacInput() override {
        if (port_ != 0) {
            if (source_ != 0) {
                MIDIPortDisconnectSource(port_, source_);
            }
            MIDIPortDispose(port_);
        }
    }

    /// Copies are not permitted.
    MacInput(const MacInput&) = delete;
    /// Copies are not permitted.
    MacInput& operator=(const MacInput&) = delete;

    /// Makes the port and connects the source.
    Result<void> start(MIDIEndpointRef source) {
        if (MIDIInputPortCreate(client_, CFSTR("DeckCast input"), &MacInput::read, this, &port_) != noErr) {
            port_ = 0;
            return fail(ErrorCode::io, "Cannot make a Core MIDI input port.");
        }
        if (MIDIPortConnectSource(port_, source, nullptr) != noErr) {
            return fail(ErrorCode::io, "Cannot connect the Core MIDI source.");
        }
        source_ = source;
        return {};
    }

    /// Refuses to write to an input.
    Result<void> send(std::span<const std::uint8_t>) override {
        return fail(ErrorCode::unsupported, "A MIDI input port cannot send.");
    }

    /// Tells if the source still exists.
    [[nodiscard]] bool alive() const noexcept override {
        SInt32 offline = 0;
        return source_ != 0 && MIDIObjectGetIntegerProperty(source_, kMIDIPropertyOffline, &offline) == noErr &&
               offline == 0;
    }

private:
    /// Receives the packets of the source on a thread of Core MIDI.
    static void read(const MIDIPacketList* list, void* context, void*) {
        auto* self = static_cast<MacInput*>(context);
        const MIDIPacket* packet = &list->packet[0];
        for (UInt32 i = 0; i < list->numPackets; ++i) {
            self->receiver_(std::span<const std::uint8_t>(packet->data, packet->length));
            packet = MIDIPacketNext(packet);
        }
    }

    MIDIClientRef client_;
    MidiReceiver receiver_;
    MIDIPortRef port_{0};
    MIDIEndpointRef source_{0};
};

/// An output port of the client, for one destination.
class MacOutput final : public MidiConnection {
public:
    /// Uses an output port and a destination. The connection owns the port.
    MacOutput(MIDIPortRef port, MIDIEndpointRef destination) : port_(port), destination_(destination) {}

    /// Disposes of the port.
    ~MacOutput() override { MIDIPortDispose(port_); }

    /// Copies are not permitted.
    MacOutput(const MacOutput&) = delete;
    /// Copies are not permitted.
    MacOutput& operator=(const MacOutput&) = delete;

    /// Sends the bytes in packets of at most 256 bytes.
    Result<void> send(std::span<const std::uint8_t> bytes) override {
        std::lock_guard lock(mutex_);
        std::size_t done = 0;
        while (done < bytes.size()) {
            const std::size_t part = std::min<std::size_t>(256, bytes.size() - done);
            alignas(MIDIPacketList) std::uint8_t storage[1024];
            auto* list = reinterpret_cast<MIDIPacketList*>(storage);
            MIDIPacket* packet = MIDIPacketListInit(list);
            packet = MIDIPacketListAdd(list, sizeof(storage), packet, 0, part, bytes.data() + done);
            if (packet == nullptr || MIDISend(port_, destination_, list) != noErr) {
                alive_ = false;
                return fail(ErrorCode::io, "A Core MIDI write failed.");
            }
            done += part;
        }
        return {};
    }

    /// Tells if the last write worked.
    [[nodiscard]] bool alive() const noexcept override { return alive_.load(); }

private:
    MIDIPortRef port_;
    MIDIEndpointRef destination_;
    std::mutex mutex_;
    std::atomic<bool> alive_{true};
};

/// The sources and destinations of Core MIDI.
class CoreMidiBackend final : public MidiBackend {
public:
    /// Releases the client.
    ~CoreMidiBackend() override {
        if (client_ != 0) {
            MIDIClientDispose(client_);
        }
    }

    /// Gives the sources as inputs and the destinations as outputs.
    Result<std::vector<MidiPort>> ports() override {
        std::vector<MidiPort> out;
        for (ItemCount i = 0; i < MIDIGetNumberOfSources(); ++i) {
            const MIDIEndpointRef e = MIDIGetSource(i);
            out.push_back({"coremidi:" + std::to_string(unique_id(e)), string_property(e, kMIDIPropertyDisplayName),
                           PortDirection::input});
        }
        for (ItemCount i = 0; i < MIDIGetNumberOfDestinations(); ++i) {
            const MIDIEndpointRef e = MIDIGetDestination(i);
            out.push_back({"coremidi:" + std::to_string(unique_id(e)), string_property(e, kMIDIPropertyDisplayName),
                           PortDirection::output});
        }
        return out;
    }

    /// Connects an input port of the client to a source.
    Result<std::unique_ptr<MidiConnection>> open_input(const MidiPort& port, MidiReceiver receiver) override {
        if (auto ok = ensure_client(); !ok) {
            return ok.error();
        }
        const MIDIEndpointRef source = find_endpoint(parse_id(port.id), PortDirection::input);
        if (source == 0) {
            return fail(ErrorCode::not_found, "The MIDI port " + port.name + " is not connected.");
        }
        auto input = std::make_unique<MacInput>(client_, std::move(receiver));
        if (auto ok = input->start(source); !ok) {
            return ok.error();
        }
        return std::unique_ptr<MidiConnection>(std::move(input));
    }

    /// Makes an output port of the client for a destination.
    Result<std::unique_ptr<MidiConnection>> open_output(const MidiPort& port) override {
        if (auto ok = ensure_client(); !ok) {
            return ok.error();
        }
        const MIDIEndpointRef destination = find_endpoint(parse_id(port.id), PortDirection::output);
        if (destination == 0) {
            return fail(ErrorCode::not_found, "The MIDI port " + port.name + " is not connected.");
        }
        MIDIPortRef out = 0;
        if (MIDIOutputPortCreate(client_, CFSTR("DeckCast output"), &out) != noErr) {
            return fail(ErrorCode::io, "Cannot make a Core MIDI output port.");
        }
        return std::unique_ptr<MidiConnection>(new MacOutput(out, destination));
    }

private:
    /// Makes the Core MIDI client the first time.
    Result<void> ensure_client() {
        if (client_ == 0 && MIDIClientCreate(CFSTR("DeckCast"), nullptr, nullptr, &client_) != noErr) {
            client_ = 0;
            return fail(ErrorCode::io, "Cannot make a Core MIDI client.");
        }
        return {};
    }

    MIDIClientRef client_{0};
};

}  // namespace

/// Gives the Core MIDI back end.
std::unique_ptr<MidiBackend> make_system_backend() {
    return std::make_unique<CoreMidiBackend>();
}

}  // namespace dc::control

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/hub.hpp>

#include <algorithm>
#include <iterator>

namespace dc::control {

/// One open controller. The input connection is the last member, so it is destroyed first: after
/// that, the back end does not call the receiver.
struct ControllerHub::Device {
    MidiPort input;                       ///< The input port.
    std::optional<MidiPort> output;       ///< The output port of the lights, if any.
    std::string name;                     ///< The device name.
    std::optional<ControlMapper> mapper;  ///< The mapper of the preset, if any.
    MidiParser parser;                    ///< The parser of the input stream.
    std::vector<ControlEvent> scratch;    ///< The events of one message.
    std::unique_ptr<MidiConnection> out;  ///< The output connection, if any.
    std::unique_ptr<MidiConnection> in;   ///< The input connection.

    /// Gives the public description of the device.
    [[nodiscard]] HubDevice describe() const {
        return {input.id, name, mapper ? mapper->preset().name : std::string{}, out != nullptr};
    }
};

/// Makes a hub with a back end, presets and settings.
ControllerHub::ControllerHub(std::unique_ptr<MidiBackend> backend, std::vector<Preset> presets, HubOptions options)
    : backend_(std::move(backend)), presets_(std::move(presets)), options_(options) {}

/// Checks the presets and makes a hub.
Result<std::unique_ptr<ControllerHub>> ControllerHub::make(std::unique_ptr<MidiBackend> backend,
                                                           std::vector<Preset> presets, HubOptions options) {
    if (!backend) {
        return fail(ErrorCode::invalid_argument, "A hub needs a MIDI back end.");
    }
    for (const auto& p : presets) {
        if (auto ok = validate_preset(p); !ok) {
            return ok.error();
        }
    }
    return std::unique_ptr<ControllerHub>(new ControllerHub(std::move(backend), std::move(presets), options));
}

/// Closes the inputs first, without the lock, so that no receiver waits for it.
ControllerHub::~ControllerHub() {
    std::vector<std::unique_ptr<Device>> closing;
    {
        std::lock_guard lock(mutex_);
        closing.swap(devices_);
    }
    for (auto& d : closing) {
        d->in.reset();
    }
}

/// Reads bytes of a device: MIDI learn, or the events of its mapper.
void ControllerHub::receive(Device& device, std::span<const std::uint8_t> bytes) {
    std::lock_guard lock(mutex_);
    device.parser.feed(bytes, [&](const MidiMessage& message) {
        if (learning_) {
            const bool channel_message =
                message.type == MessageType::note_on || message.type == MessageType::note_off ||
                message.type == MessageType::control_change || message.type == MessageType::pitch_bend ||
                message.type == MessageType::channel_pressure;
            if (channel_message && learn_device_.empty()) {
                learn_device_ = device.input.id;
            }
            if (learn_device_ == device.input.id) {
                learner_.add(message);
            }
            return;
        }
        if (!device.mapper) {
            return;
        }
        device.scratch.clear();
        device.mapper->process(message, device.scratch);
        for (const auto& e : device.scratch) {
            if (events_.size() >= options_.max_events) {
                events_.erase(events_.begin());
                ++dropped_;
            }
            events_.push_back(
                {device.input.id, std::string(e.action), e.target, e.kind, e.value, std::string(e.layer)});
        }
    });
}

/// Encodes messages and writes them to the output of a device.
void ControllerHub::send_messages(Device& device, const std::vector<MidiMessage>& messages) {
    if (!device.out || messages.empty()) {
        return;
    }
    std::vector<std::uint8_t> bytes;
    bytes.reserve(messages.size() * 3);
    for (const auto& m : messages) {
        const auto e = encode(m);
        bytes.insert(bytes.end(), e.view().begin(), e.view().end());
    }
    [[maybe_unused]] const auto ok = device.out->send(bytes);
}

/// Gives a new mapper the kept states and values, and sends all its lights.
void ControllerHub::prepare_mapper(Device& device) {
    if (!device.mapper) {
        return;
    }
    std::vector<MidiMessage> lights;
    for (const auto& [key, value] : values_) {
        device.mapper->set_value(key.first, key.second, value);
    }
    for (const auto& [key, value] : states_) {
        device.mapper->feedback(key.first, key.second, value, lights);
    }
    lights.clear();
    device.mapper->refresh(lights);
    send_messages(device, lights);
}

/// Closes removed and failed controllers, and opens new ones with their presets.
Result<std::vector<HubChange>> ControllerHub::scan() {
    std::lock_guard scan_lock(scan_mutex_);
    auto listed = backend_->ports();
    if (!listed) {
        return listed.error();
    }
    const auto& ports = listed.value();
    std::vector<HubChange> changes;
    std::vector<std::unique_ptr<Device>> closing;
    std::vector<MidiPort> open_inputs;
    {
        std::lock_guard lock(mutex_);
        for (auto it = devices_.begin(); it != devices_.end();) {
            const bool present = std::find(ports.begin(), ports.end(), (*it)->input) != ports.end();
            if (!present || !(*it)->in->alive()) {
                changes.push_back({false, (*it)->describe()});
                closing.push_back(std::move(*it));
                it = devices_.erase(it);
            } else {
                open_inputs.push_back((*it)->input);
                ++it;
            }
        }
    }
    // Close without the lock: a receiver that waits for the lock must end first.
    for (auto& d : closing) {
        d->in.reset();
    }
    closing.clear();

    for (const auto& port : ports) {
        if (port.direction != PortDirection::input || is_system_port(port.name) ||
            std::find(open_inputs.begin(), open_inputs.end(), port) != open_inputs.end()) {
            continue;
        }
        const int preset = choose_preset(presets_, port.name);
        if (preset < 0 && !options_.open_unmatched) {
            continue;
        }
        auto device = std::make_unique<Device>();
        device->input = port;
        device->name = device_name(port.name);
        if (preset >= 0) {
            auto mapper = ControlMapper::make(presets_[static_cast<std::size_t>(preset)]);
            if (!mapper) {
                return mapper.error();
            }
            device->mapper.emplace(std::move(mapper).value());
        }
        if (const int o = find_paired_output(port, ports); o >= 0) {
            auto out = backend_->open_output(ports[static_cast<std::size_t>(o)]);
            if (out) {
                device->output = ports[static_cast<std::size_t>(o)];
                device->out = std::move(out).value();
            }
        }
        Device* raw = device.get();
        auto in =
            backend_->open_input(port, [this, raw](std::span<const std::uint8_t> bytes) { receive(*raw, bytes); });
        if (!in) {
            continue;  // The device is busy or was removed. The next scan tries again.
        }
        std::lock_guard lock(mutex_);
        device->in = std::move(in).value();
        prepare_mapper(*device);
        changes.push_back({true, device->describe()});
        devices_.push_back(std::move(device));
    }
    return changes;
}

/// Gives the open controllers.
std::vector<HubDevice> ControllerHub::devices() const {
    std::lock_guard lock(mutex_);
    std::vector<HubDevice> out;
    for (const auto& d : devices_) {
        out.push_back(d->describe());
    }
    return out;
}

/// Moves the queued events to out.
std::size_t ControllerHub::take_events(std::vector<HubEvent>& out) {
    std::lock_guard lock(mutex_);
    const auto count = events_.size();
    std::move(events_.begin(), events_.end(), std::back_inserter(out));
    events_.clear();
    return count;
}

/// Gives the number of dropped events.
std::uint64_t ControllerHub::dropped_events() const {
    std::lock_guard lock(mutex_);
    return dropped_;
}

/// Sends a state to the lights of all controllers.
void ControllerHub::feedback(std::string_view action, int target, double value) {
    std::lock_guard lock(mutex_);
    states_[{std::string(action), target}] = value;
    std::vector<MidiMessage> messages;
    for (auto& d : devices_) {
        if (d->mapper) {
            messages.clear();
            d->mapper->feedback(action, target, value, messages);
            send_messages(*d, messages);
        }
    }
}

/// Gives a value of the application to all mappers.
void ControllerHub::set_value(std::string_view action, int target, double value) {
    std::lock_guard lock(mutex_);
    values_[{std::string(action), target}] = value;
    for (auto& d : devices_) {
        if (d->mapper) {
            d->mapper->set_value(action, target, value);
        }
    }
}

/// Changes the preset of an open controller and sets its lights.
Result<void> ControllerHub::set_preset(std::string_view device, Preset preset) {
    auto mapper = ControlMapper::make(std::move(preset));
    if (!mapper) {
        return mapper.error();
    }
    std::lock_guard lock(mutex_);
    for (auto& d : devices_) {
        if (d->input.id == device) {
            d->mapper.emplace(std::move(mapper).value());
            prepare_mapper(*d);
            return {};
        }
    }
    return fail(ErrorCode::not_found, "The controller " + std::string(device) + " is not open.");
}

/// Starts MIDI learn with an empty learner.
void ControllerHub::start_learn() {
    std::lock_guard lock(mutex_);
    learning_ = true;
    learn_device_.clear();
    learner_.reset();
}

/// Gives the learned control when the learner is sure.
std::optional<HubLearned> ControllerHub::learn_result() const {
    std::lock_guard lock(mutex_);
    if (!learning_) {
        return std::nullopt;
    }
    if (auto r = learner_.result()) {
        return HubLearned{learn_device_, *r};
    }
    return std::nullopt;
}

/// Stops MIDI learn and gives the best guess.
std::optional<HubLearned> ControllerHub::finish_learn() {
    std::lock_guard lock(mutex_);
    if (!learning_) {
        return std::nullopt;
    }
    learning_ = false;
    if (auto r = learner_.finish()) {
        return HubLearned{learn_device_, *r};
    }
    return std::nullopt;
}

}  // namespace dc::control

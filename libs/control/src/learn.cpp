// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/learn.hpp>

#include <algorithm>

namespace dc::control {

namespace {

/// The number of CC values before the learner is sure of an absolute control or an encoder.
constexpr std::size_t sure_count = 6;

/// Tells if a value is near 0 from above: 1 to 15.
bool low(int v) noexcept {
    return v >= 1 && v <= 15;
}

/// Tells if a value is near 128 from below: 113 to 127.
bool high(int v) noexcept {
    return v >= 113 && v <= 127;
}

/// Tells if a value is near 64 from below: 49 to 63.
bool below_mid(int v) noexcept {
    return v >= 49 && v <= 63;
}

/// Tells if a value is near 64 from above: 65 to 79.
bool above_mid(int v) noexcept {
    return v >= 65 && v <= 79;
}

}  // namespace

/// Forgets all messages.
void ControlLearner::reset() noexcept {
    control_.reset();
    fixed_.reset();
    values_.clear();
    nrpn_msb_ = -1;
    nrpn_lsb_ = -1;
    nrpn_channel_ = -1;
}

/// Reads one message, and keeps the values of the first control.
void ControlLearner::add(const MidiMessage& message) {
    const auto channel = static_cast<std::uint8_t>(message.channel & 0x0FU);
    if (control_ && control_->channel != channel) {
        return;
    }
    switch (message.type) {
        case MessageType::note_on:
        case MessageType::note_off:
            if (!control_) {
                control_ = ControlId{ControlKind::note, channel, message.data1};
                fixed_ = Encoding::button;
            }
            return;
        case MessageType::pitch_bend:
            if (!control_) {
                control_ = ControlId{ControlKind::pitch_bend, channel, 0};
                fixed_ = Encoding::absolute;
            }
            return;
        case MessageType::channel_pressure:
            if (!control_) {
                control_ = ControlId{ControlKind::channel_pressure, channel, 0};
                fixed_ = Encoding::absolute;
            }
            return;
        case MessageType::control_change: break;
        default: return;
    }
    const auto number = static_cast<std::uint8_t>(message.data1 & 0x7FU);
    const auto value = static_cast<std::uint8_t>(message.data2 & 0x7FU);
    if (number == 99 || number == 98) {
        if (control_ && control_->kind != ControlKind::nrpn) {
            return;
        }
        (number == 99 ? nrpn_msb_ : nrpn_lsb_) = value;
        nrpn_channel_ = channel;
        return;
    }
    if (nrpn_msb_ >= 0 && nrpn_lsb_ >= 0 && nrpn_channel_ == channel &&
        (number == 6 || number == 38 || number == 96 || number == 97)) {
        const auto param = static_cast<std::uint16_t>((nrpn_msb_ << 7) | nrpn_lsb_);
        if (!control_) {
            control_ = ControlId{ControlKind::nrpn, channel, param};
        }
        if (control_->kind != ControlKind::nrpn || control_->number != param) {
            return;
        }
        if (number == 96 || number == 97) {
            fixed_ = Encoding::relative_twos;  // Increment and decrement: any relative encoding works.
        } else if (number == 6 && !fixed_) {
            values_.push_back(value);
        } else if (number == 38) {
            fixed_ = Encoding::absolute;
        }
        return;
    }
    if (!control_) {
        control_ = ControlId{ControlKind::cc, channel, number};
        values_.push_back(value);
        return;
    }
    if (control_->kind == ControlKind::cc && control_->number < 32 && number == control_->number + 32) {
        control_->kind = ControlKind::cc14;
        fixed_ = Encoding::absolute;
        return;
    }
    if (control_->kind == ControlKind::cc && control_->number == number) {
        values_.push_back(value);
    }
}

/// Classifies the values of a 7-bit CC, and tells if the result is sure.
Encoding ControlLearner::classify(bool& sure) const {
    sure = false;
    if (values_.empty()) {
        return Encoding::absolute;
    }
    const bool all_button =
        std::all_of(values_.begin(), values_.end(), [](std::uint8_t v) { return v == 0 || v >= 64; });
    const bool has_zero = std::find(values_.begin(), values_.end(), std::uint8_t{0}) != values_.end();
    std::vector<std::uint8_t> distinct(values_);
    std::sort(distinct.begin(), distinct.end());
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    if (all_button && has_zero && distinct.size() == 2) {
        sure = true;
        return Encoding::button;
    }
    bool repeats = false;
    for (std::size_t i = 1; i < values_.size(); ++i) {
        repeats = repeats || values_[i] == values_[i - 1];
    }
    const auto all = [this](auto test) {
        return std::all_of(values_.begin(), values_.end(), [&](std::uint8_t v) { return test(v); });
    };
    const auto any = [this](auto test) {
        return std::any_of(values_.begin(), values_.end(), [&](std::uint8_t v) { return test(v); });
    };
    const bool enough = values_.size() >= sure_count;
    if (repeats && !has_zero) {
        if (all([](int v) { return low(v) || high(v); })) {
            sure = enough && any([](int v) { return low(v); }) && any([](int v) { return high(v); });
            return Encoding::relative_twos;
        }
        if (all([](int v) { return low(v) || above_mid(v); }) && any([](int v) { return low(v); })) {
            sure = enough && any([](int v) { return above_mid(v); });
            return Encoding::relative_sign;
        }
        if (all([](int v) { return below_mid(v) || above_mid(v); })) {
            sure = enough && any([](int v) { return below_mid(v); }) && any([](int v) { return above_mid(v); });
            return Encoding::relative_offset;
        }
    }
    sure = enough && distinct.size() >= 4;
    return Encoding::absolute;
}

/// Gives the control when the learner is sure.
std::optional<LearnedControl> ControlLearner::result() const {
    if (!control_) {
        return std::nullopt;
    }
    if (fixed_) {
        return LearnedControl{*control_, *fixed_};
    }
    bool sure = false;
    const auto encoding = classify(sure);
    if (!sure) {
        return std::nullopt;
    }
    return LearnedControl{*control_, encoding};
}

/// Gives the best guess from the messages so far.
std::optional<LearnedControl> ControlLearner::finish() const {
    if (!control_) {
        return std::nullopt;
    }
    if (fixed_) {
        return LearnedControl{*control_, *fixed_};
    }
    bool sure = false;
    return LearnedControl{*control_, classify(sure)};
}

}  // namespace dc::control

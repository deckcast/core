// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The triggers of a station: they connect a button, a contact or a cue tone to a command. The drivers of the devices
/// are in the programs and in dc_control. The parts here have no database and no clock.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast/command.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dc::broadcast {

using TriggerId = s64;  ///< The key of a trigger.

/// Where a trigger comes from. The values are in the database: do not change them.
enum class TriggerSource : u8 {
    contact = 0,   ///< A contact of a studio device (GPI), for example the start button of a mixer channel.
    control = 1,   ///< An action of dc_control, for example a pad of a MIDI controller.
    key = 2,       ///< A key of the keyboard.
    cue_tone = 3,  ///< A sequence of tones in the audio of a network (see CueToneReader).
    network = 4,   ///< A message from a different program.
};

/// The number of trigger sources.
inline constexpr usize trigger_source_count = 5;

/// Gives the name of a source in English, for logs and messages.
[[nodiscard]] std::string_view name_of(TriggerSource source) noexcept;

/// Tells if an input of the source stays on for some time, for example a contact that is closed. A cue tone and a
/// network message occur only at one time.
[[nodiscard]] constexpr bool has_level(TriggerSource source) noexcept {
    return source != TriggerSource::cue_tone && source != TriggerSource::network;
}

/// A connection from an input to a command.
struct Trigger {
    TriggerId id{0};                               ///< The key. 0 for a new trigger.
    ChannelId channel{0};                          ///< The channel. It does not change.
    TriggerSource source{TriggerSource::contact};  ///< Where it comes from.
    std::string input;                             ///< The input, for example "Mixer 3" or the digits of a cue tone.
    bool on_release{false};                        ///< Starts the command when the input goes off, not on.
    s64 guard_ms{250};   ///< After a start, the trigger does nothing for this time. It stops contact bounce.
    bool enabled{true};  ///< False keeps the trigger but does not use it.
    Command command;     ///< What it does.

    friend bool operator==(const Trigger&, const Trigger&) = default;
};

/// Checks the values of a trigger. Gives ErrorCode::invalid_argument when one is not correct.
[[nodiscard]] Result<void> check(const Trigger& trigger);

/// Finds the commands of the inputs. For one control thread.
class TriggerMap {
public:
    /// Takes the triggers of one channel. A trigger that is not enabled has no effect.
    explicit TriggerMap(std::vector<Trigger> triggers = {});

    /// Replaces the triggers. The states of the inputs stay, so that a held button does not start a command again.
    void load(std::vector<Trigger> triggers);

    /// Tells the present state of an input and starts no command. Call it for each input when the program starts and
    /// when a device connects. Without it, a contact that is already closed starts its command.
    void set_level(TriggerSource source, std::string_view input, bool on);

    /// Gives a state of an input to the map. A driver can also give the same state many times.
    /// @param source  Where it comes from.
    /// @param input   The input.
    /// @param on      The state. A source without a level ignores it.
    /// @param now_ms  The time, UTC.
    /// @return The commands to do now, in the order of the triggers.
    [[nodiscard]] std::vector<Command> update(TriggerSource source, std::string_view input, bool on, s64 now_ms);

private:
    /// A trigger with its last start.
    struct Entry {
        Trigger trigger;             ///< The trigger.
        std::optional<s64> last_ms;  ///< The last start, UTC.
    };

    /// Gives the key of an input in the two maps.
    [[nodiscard]] static std::string key_of(TriggerSource source, std::string_view input);

    std::unordered_map<std::string, std::vector<Entry>> entries_;  ///< The triggers of each input.
    std::unordered_map<std::string, bool> levels_;                 ///< The last state of each input.
};

}  // namespace dc::broadcast

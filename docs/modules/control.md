# dc_control

`dc_control` is layer 3 of core. It connects MIDI controllers to the actions of an application: MIDI 1.0 messages, mapping presets, the mapper, MIDI learn and the lights of a controller. It uses `dc_base` and nlohmann/json.

This part (C1) has no device access. The application reads the bytes of the device and sends the bytes of the lights. Device access on Linux, macOS and Windows comes in part C2. MIDI clock and HID controllers come in part C3.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/control/midi.hpp` | `MessageType`, `MidiMessage`, `note_on`, `note_off`, `control_change`, `pitch_bend`, `encode`, `encode_sysex` and `MidiParser` |
| `deckcast/control/preset.hpp` | `ControlKind`, `ControlId`, `Encoding`, `ButtonMode`, `Binding`, `Modifier`, `Light`, `Preset`, `validate_preset`, `parse_preset`, `preset_json`, `preset_matches` and `choose_preset` |
| `deckcast/control/mapper.hpp` | `EventKind`, `ControlEvent` and `ControlMapper` |
| `deckcast/control/learn.hpp` | `LearnedControl` and `ControlLearner` |

## MIDI messages

`MidiParser` reads the bytes of one MIDI stream. Give it the bytes in parts of any size with `feed()`. It calls a function for each complete message.

- Running status: data bytes after a channel message use its status again.
- Real-time messages (clock, start, continue, stop, active sensing and reset) can come between the bytes of another message. They do not change the state of the parser.
- A system common message (time code, song position, song select and tune request) ends the running status.
- System exclusive data: `sysex()` gives the data without F0 and F7 during the call. Data that is longer than the limit of the parser (4096 bytes by default) is dropped. A status byte before F7 also drops the data.
- `dropped()` counts the bytes that the parser did not use.

`encode()` gives the bytes of a message with its full status byte. `encode_sysex()` gives F0, the data and F7.

## Presets

A preset tells which control does which action. The application names its actions, for example `deck.play` or `mixer.crossfader`. A target selects the deck, the channel or the slot of the action.

A control is one of these kinds:

| Kind | Messages |
| --- | --- |
| `note` | Note on and note off of one key |
| `cc` | One 7-bit control change |
| `cc14` | A 14-bit control change: the MSB on controller n (0 to 31) and the LSB on controller n + 32 |
| `pitch_bend` | The 14-bit pitch bend of a channel |
| `nrpn` | A non-registered parameter number: CC 99 and 98 select the parameter, CC 6 and 38 give the value, CC 96 and 97 add 1 or subtract 1 |
| `channel_pressure` | The channel pressure |

The encoding tells how the values become events:

| Encoding | Values | Kinds |
| --- | --- | --- |
| `absolute` | A position from 0 to 1 | All |
| `button` | A press and a release. A note on with a velocity, or a CC value of 64 or more, is a press | `note`, `cc` |
| `relative_twos` | 1 to 63 is +1 to +63. 127 to 65 is -1 to -63 | `cc`, `nrpn` |
| `relative_offset` | 65 to 127 is +1 to +63. 63 to 1 is -1 to -63. 64 is 0 | `cc`, `nrpn` |
| `relative_sign` | 1 to 63 is +1 to +63. 65 to 127 is -1 to -63 | `cc`, `nrpn` |

A binding can also have these settings:

- `mode`: `momentary` gives a press and a release. `toggle` changes the value between 0 and 1 on each press.
- `layer`: the layer of the binding. An empty layer is the base layer.
- `invert`: gives 1 minus the value, or the negative delta.
- `soft_takeover`: for an absolute control. See [Soft takeover](#soft-takeover).
- `sensitivity`: the factor of the delta of an encoder.

A modifier is a note or a 7-bit CC that selects a layer, for example a shift button. A momentary modifier selects its layer while it is held. A toggle modifier selects its layer and releases it on each press.

A light is a note or a 7-bit CC that shows a state of the application. A normal light sends its `on` value for a state of 0.5 or more, and its `off` value for a lower state. A scaled light sends a value between `off` and `on`, for example for a level meter.

`validate_preset()` refuses:

- a value out of its range (`invalid_argument`);
- an encoding that the kind of control cannot give (`invalid_argument`);
- soft takeover on a control that is not absolute (`invalid_argument`);
- two bindings of the same control in the same layer (`conflict`). A `cc14` control also uses its LSB controller;
- a modifier control that a binding also uses (`conflict`).

### Preset file

A preset file is JSON. Channels are 1 to 16 in the file. A missing field has its default value.

```json
{
  "format": 1,
  "name": "Two decks",
  "device": "Example DJ",
  "modifiers": [
    {"layer": "shift", "control": {"type": "note", "channel": 1, "number": 63}, "mode": "momentary"}
  ],
  "bindings": [
    {"action": "deck.play", "target": 0, "control": {"type": "note", "channel": 1, "number": 11},
     "encoding": "button"},
    {"action": "deck.cue", "target": 0, "control": {"type": "note", "channel": 1, "number": 11},
     "encoding": "button", "layer": "shift"},
    {"action": "deck.tempo", "target": 0, "control": {"type": "cc14", "channel": 1, "number": 0},
     "soft_takeover": true, "invert": true},
    {"action": "deck.jog", "target": 0, "control": {"type": "cc", "channel": 1, "number": 33},
     "encoding": "relative_offset", "sensitivity": 0.5}
  ],
  "lights": [
    {"action": "deck.play", "target": 0, "control": {"type": "note", "channel": 1, "number": 11},
     "on": 127, "off": 1}
  ]
}
```

`parse_preset()` reads a preset file and checks it. A file with a newer `format` gives `unsupported`. `preset_json()` writes a preset file with all fields.

`preset_matches()` tells if the `device` text of a preset is part of a device name, without case. `choose_preset()` gives the preset with the longest matching `device` text. A preset with no `device` text matches no device.

## The mapper

`ControlMapper::make()` makes a mapper for a preset. `process()` reads one message and adds its events to a list. Each event has the action, the target, the layer of the binding, a kind and a value:

| Kind | Value |
| --- | --- |
| `press` | The velocity, 0 to 1 |
| `release` | 0 |
| `value` | The new value of an absolute control or a toggle button, 0 to 1 |
| `delta` | The steps of an encoder times the sensitivity |

The action and the layer of an event point into the preset of the mapper. They are valid while the mapper exists.

The mapper looks for a binding in the active layers first, the most recent layer first. When no active layer has a binding for the control, the mapper uses the binding of the base layer.

For a 14-bit CC, the MSB gives a value with an LSB of 0, as MIDI 1.0 specifies. The LSB then gives the exact value. For an NRPN, the data entry MSB and LSB work in the same way. A registered parameter number (CC 101 or 100) ends the NRPN selection. The mapper reads CC 6, 38, 96, 97, 98, 99, 100 and 101 as NRPN messages only on channels that have NRPN bindings.

A momentary button that sends a second press with no release gives no second event.

The mapper is not thread safe. Use it from one thread, for example the thread that reads the MIDI input.

### Soft takeover

A fader or a knob can be in a different position from the value in the application, for example after the application loads a track or after a change of layer. Then a move of the control makes the value jump. Soft takeover stops this.

1. Tell the mapper each value of the application with `set_value()`.
2. When the value of the application changes by more than the threshold from the last position of the control, the control does not give events.
3. The control gives events again when it comes near the value (within the threshold), or when it crosses the value between two messages.

The default threshold is 3/127. `set_takeover_threshold()` changes it. A control with no value from the application works at once.

### Lights

`feedback()` gives the MIDI messages that set the lights of a state. It gives a message only when the value of a light changes. `refresh()` gives a message for each light with its last value, for example after the device was connected again. A light with no value yet gets its `off` value.

## MIDI learn

`ControlLearner` finds the control that a person moves. Give it the messages of the device with `add()`. `result()` gives the control when the learner is sure. `finish()` gives the best guess, for example when the person stops.

- A note is a button at once.
- Pitch bend and channel pressure are absolute at once.
- CC n (0 to 31) followed by CC n + 32 is a 14-bit control.
- CC 99 and 98 followed by data entry is an NRPN. Increment and decrement give a relative encoding.
- A CC that gives 0 and one value of 64 or more is a button.
- A CC that gives the same value again, with values near 1 and 127, near 63 and 65, or near 1 and 65, is an encoder. Tell the person to turn an encoder in both directions: one direction does not tell the encodings apart.
- A CC that moves through 4 or more values in 6 or more messages is absolute.

After the first control, the learner ignores the messages of other controls.

## Tests

The MIDI tests read channel messages, running status, real-time bytes in other messages, system common messages, bytes with no status and system exclusive data. They encode messages of each type and read them back.

The preset tests read and write a preset with each kind of control, and check each error and each conflict. They check the choice of a preset for a device name.

The mapper tests check momentary and toggle buttons, absolute values of each kind, the three encoder encodings, NRPN with increment and decrement, momentary and toggle layers, soft takeover (crossing, the threshold, and a value that does not change), and lights.

The learn tests check notes, pitch bend, buttons, faders, the three encoder encodings, 14-bit controls and NRPN.

## Benchmarks

`dc_control_bench` measures the parse and the mapping of 1000 messages of a controller with 4 decks and 196 bindings (`BM_MapMessages`), and the light messages of 4 decks (`BM_Feedback`).

Results on the development container (GCC, Release): about 5 million messages each second, and 1.2 µs for the lights of 4 decks.

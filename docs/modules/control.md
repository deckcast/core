# dc_control

`dc_control` is layer 3 of core. It connects MIDI controllers and USB HID controllers to the actions of an application: MIDI 1.0 messages, HID reports, mapping presets, the mapper, MIDI learn and the lights of a controller. It also finds the MIDI and HID devices of the system and connects them. It uses `dc_base`, nlohmann/json and pugixml. On macOS it uses Core MIDI and IOKit, and on Windows the multimedia API (winmm) and the HID API (hid and setupapi). On Linux it uses the raw MIDI and hidraw device files of the kernel and needs no library.

It also follows and sends MIDI clock, and reads MIDI time code. It sends light values to lamps with DMX512, through a USB interface or through Art-Net on the network. Art-Net needs `dc_net`. Without `dc_net`, all the other parts work.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/control/midi.hpp` | `MessageType`, `MidiMessage`, `note_on`, `note_off`, `control_change`, `pitch_bend`, `encode`, `encode_sysex` and `MidiParser` |
| `deckcast/control/preset.hpp` | `ControlKind`, `ControlId`, `Encoding`, `ButtonMode`, `Binding`, `Modifier`, `Light`, `Preset`, `validate_preset`, `parse_preset`, `preset_json`, `preset_matches` and `choose_preset` |
| `deckcast/control/mapper.hpp` | `EventKind`, `ControlEvent` and `ControlMapper` |
| `deckcast/control/learn.hpp` | `LearnedControl` and `ControlLearner` |
| `deckcast/control/device.hpp` | `PortDirection`, `MidiPort`, `MidiReceiver`, `MidiConnection`, `MidiBackend`, `make_system_backend`, `device_name`, `find_paired_output` and `is_system_port` |
| `deckcast/control/clock.hpp` | `clock_pulses_per_beat`, `ClockFollower`, `ClockGenerator`, `FrameRate`, `TimeCode`, `time_code_seconds` and `TimeCodeReader` |
| `deckcast/control/hid.hpp` | `HidDeviceInfo`, `HidReport`, `HidReceiver`, `HidConnection`, `HidBackend`, `make_system_hid_backend`, `hid_device_name`, `HidDescriptorInfo`, `parse_hid_descriptor`, `hid_field`, `hid_signed` and `set_hid_field` |
| `deckcast/control/serato_import.hpp` | `SeratoImportOptions`, `SeratoImport`, `SeratoFileImport`, `import_serato_xml`, `import_serato_file` and `import_serato_folder` |
| `deckcast/control/rekordbox_import.hpp` | `RekordboxImportOptions`, `RekordboxImport`, `RekordboxFileImport`, `import_rekordbox_csv`, `import_rekordbox_file` and `import_rekordbox_folder` |
| `deckcast/control/dmx.hpp` | `dmx_channels`, `DmxFrame`, `LightDevices`, `LightPort`, `LightOutputOptions`, `LightState`, `LightStatus` and `LightOutput` |
| `deckcast/control/usb_dmx.hpp` | `make_usb_dmx_port`, and the messages of the USB interface: `UsbDmxLabel`, `UsbDmxMessage`, `write_usb_dmx`, `write_usb_dmx_frame` and `UsbDmxReader` |
| `deckcast/control/art_net.hpp` | `ArtNetOptions`, `make_art_net_port`, and the messages of Art-Net: `ArtDmxMessage`, `write_art_dmx`, `art_poll`, `ArtNode` and `read_art_poll_reply` |
| `deckcast/control/serial.hpp` | `UsbIds`, `parse_hardware_id`, `SerialPortInfo`, `SerialConnection`, `SerialBackend` and `make_system_serial_backend` |
| `deckcast/control/hub.hpp` | `HubEvent`, `HubDevice`, `HubChange`, `HubLearned`, `HubOptions` and `ControllerHub` |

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
| `hid` | A bit field of a HID input report. See [HID controllers](#hid-controllers) |

The encoding tells how the values become events:

| Encoding | Values | Kinds |
| --- | --- | --- |
| `absolute` | A position from 0 to 1 | All |
| `button` | A press and a release. A note on with a velocity, or a CC value of 64 or more, is a press | `note`, `cc` |
| `relative_twos` | 1 to 63 is +1 to +63. 127 to 65 is -1 to -63 | `cc`, `nrpn` |
| `relative_offset` | 65 to 127 is +1 to +63. 63 to 1 is -1 to -63. 64 is 0 | `cc`, `nrpn` |
| `relative_sign` | 1 to 63 is +1 to +63. 65 to 127 is -1 to -63 | `cc`, `nrpn` |
| `counter` | A counter that wraps, for example a jog wheel. The delta is the change since the last report, as a signed number of the field size | `hid` |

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

### Import of Serato MIDI presets

Serato DJ keeps the MIDI presets that a person saves as XML files in `_Serato_/MIDI/Xml` in the music folder. The importer reads these files from the computer of the person and makes presets. Serato keeps the mappings of the controllers that it supports in its own encrypted resources. The importer does not read them. Core contains no Serato files.

- `import_serato_xml()` reads the text of a file. The name that the application gives becomes the name and the device text of the preset.
- `import_serato_file()` reads a file. The file name without `.xml` is the name of the preset.
- `import_serato_folder()` reads each `.xml` file of a folder. Each file has its preset or its error.

A file has a `midi` element with one `control` element for each control:

- `channel` is 1 to 16, `control` is the note or the controller number, and `event_type` is `Note On` (a note) or `Control Change` (a 7-bit CC).
- A `userio` element with `event="click"` gives a button binding for each function element in it. A `translation` with `behaviour="toggle"` gives a toggle button.
- A `userio` element with `event="output"` gives a light for each function element in it. The `on` and `off` aliases of the `translation` give the values of the light (127 and 0 by default). The importer keeps one light of equal lights.
- The name of a function element is the Serato function, for example `censor`. `deck_id` gives the target. A `slot_id` that is not 0 comes after a dot, for example `cue_point.3`.

The `actions` of the options give the action of the application for each Serato function. A function that is not in `actions` gets the action `serato.` and the function name, or the importer skips it when `keep_unmapped` is false.

The importer skips the parts that it cannot use and adds a note: another event type, another `userio` event, a channel or a number that is not valid, or a control that an earlier control uses for another function. Serato can save the same control more than once. The importer skips an equal repeat with no note. The preset always passes `validate_preset()`.

### Import of rekordbox mapping files

rekordbox keeps its MIDI mappings in CSV files (`*.midi.csv`). The installation of rekordbox has a file for each supported controller, and a person can export their own mapping. The importer reads these files from the computer of the person and makes presets. Core contains no mapping files of rekordbox. The application asks the person for the folder or the file.

- `import_rekordbox_csv()` reads the text of a file.
- `import_rekordbox_file()` reads a file. A file with no device name gets its file name without `.midi.csv`.
- `import_rekordbox_folder()` reads each `*.midi.csv` file of a folder. Each file has its preset or its error.

The importer reads these parts of a file:

- The `@file` line gives the name and the device text of the preset.
- Lines that start with `#` are comments.
- Each other line is a row: the name, the function, the type, the input message, four deck columns, the output message, four deck columns, the options and a comment.
- A message is four hexadecimal digits: the status byte and the first data byte, for example `900B` (note 11).
- A deck column gives the MIDI channel of the deck for the message of the row, 0 to 15 (channel 1 is 0), or a message of its own, for example `9646`. Each deck column with a value gives a binding or a light with the deck as its target (0 to 3). A row with no deck values uses the channel of the message, with target -1.
- Rows with no name and no message, for example `,,,,`, are spacers.

The type of a row gives the control:

| Type | Control |
| --- | --- |
| `Button`, `JogTouch`, `Pad` and types that end in `Pad` | A note or CC button |
| `KnobSlider`, `Slider`, `RotaryAsKnob` and `JogRotateAbsPos` | An absolute CC or pitch bend |
| `Value` and `RawValue` | A note button, or an absolute CC |
| `KnobSliderHiRes` | An absolute 14-bit CC (controller 0 to 31) |
| `Rotary` | A CC encoder with the `rotary` encoding of the options (`relative_twos` by default) |
| `JogRotate`, `JogScratch` and `Difference` | A CC encoder with the `jog` encoding of the options (`relative_offset` by default) |
| `Indicator` and `JogIndicator` | Only a light |
| `IndicatorHiRes` and `JogIndicatorHiRes` | Not supported: lights are 7-bit. The row gets a note |
| `Parameter` | A setting of the device. The importer skips it with no note |

The output message of a row gives a light with the same action, on 127 and off 0. When the options column has `Min=` or `Max=`, the light is scaled from `Min` (default 0) to `Max` (default 127). The importer ignores the other options.

The `actions` of the options give the action of the application for each rekordbox function, for example `{"PlayPause", "deck.play"}`. A function that is not in `actions` gets the action `rekordbox.` and the function name, or the importer skips it when `keep_unmapped` is false.

The importer skips a row that it cannot use and adds a note: an unknown type, a message that does not fit the type, a deck column that it cannot read, or a control that an earlier row already uses. For example, some files give the same jog CC to `JogScratch` and `JogPitchBend`: the preset keeps the first row. The preset always passes `validate_preset()`. Write it with `preset_json()` to keep it as a preset file.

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

## Devices

`make_system_backend()` gives the MIDI back end of the operating system:

| System | Back end | Port identifier |
| --- | --- | --- |
| Linux | The raw MIDI device files of ALSA (`/dev/snd/midiCxDy`). The names and the directions come from `/proc/asound/cardX/midiY`. | `rawmidi:midiCxDy` |
| macOS | Core MIDI sources (inputs) and destinations (outputs), with the packet list API of MIDI 1.0 | `coremidi:` and the unique ID of the endpoint |
| Windows | The multimedia API: `midiIn` and `midiOut`. System exclusive input uses 4 buffers of 4096 bytes. | `winmm:in:` or `winmm:out:`, the index and the name |
| Other | None: `ports()` gives `unsupported` | |

`ports()` gives the ports that are connected now. `open_input()` starts to read a port: the back end calls the receiver on its own thread with parts of the MIDI stream. `open_output()` opens a port for `send()`. Destroy a connection to close it. `alive()` becomes false when the device is removed or fails.

On Linux, the raw MIDI back end sees hardware devices only, not the ports of other programs (the ALSA sequencer). A raw MIDI device can be open in one program at a time: `open_input()` gives `conflict` when another program has it.

`device_name()` removes the direction words at the end of a port name (" in", " out", " input" and " output"). `find_paired_output()` finds the output of the same device as an input: first an output with the same name, then an output with the same device name. `is_system_port()` tells if a port is not a controller: "Midi Through" on Linux and "Microsoft GS Wavetable Synth" on Windows.

## HID controllers

Some controllers use USB HID and not MIDI. A HID controller sends input reports and gets output reports. A report has a report ID (0 when the device has no IDs) and data bytes.

### HID controls

A `hid` control is a bit field of an input report. The fields of `ControlId` are:

| Field | In the file | Value |
| --- | --- | --- |
| `channel` | `report` | The report ID, 0 to 255 |
| `number` | `byte` | The byte of the first bit, after the report ID: 0 to 4095 |
| `bit` | `bit` | The first bit in the byte, 0 to 7. Bit 0 is the least significant bit |
| `size` | `size` | The number of bits, 1 to 32. The default is 1 |

A field can go over a byte boundary. The bits are least significant bit first, as HID sends them. `hid_field()` reads a field and `set_hid_field()` writes a field.

The encodings of a HID control are:

- `absolute`: the field value divided by the largest value of the field.
- `button`: a value that is not 0 is a press.
- `relative_twos`: the field is a signed number (two's complement). Each report with a value that is not 0 gives a delta.
- `counter`: the field is a counter that wraps. The delta is the change since the last report.

The first report of a field sets its start value and gives no event. Two HID controls of a preset must not use the same bits of the same report. A modifier can also be a HID control.

### HID presets

A preset has MIDI controls or HID controls, not the two. A HID preset can also have:

- `hid_usage_page`: the usage page of the top-level collection that the preset uses, for example 65280 (0xFF00, vendor). 0 (the default) is any usage page. A device with more than one collection has one HID device for each collection.
- `output_reports`: the output reports of the device, each with its `id` (0 to 255) and its `size` in bytes after the ID (1 to 4096). The IDs must be different.

A HID light is a field of 1 to 8 bits in an output report of the preset. The light gives the report ID in `report` and the field in `byte`, `bit` and `size`. The `on` and `off` values must fit in the field.

```json
{
  "format": 1,
  "name": "HID decks",
  "device": "(17cc:1710)",
  "hid_usage_page": 65280,
  "output_reports": [{"id": 128, "size": 32}],
  "bindings": [
    {"action": "deck.play", "target": 0, "control": {"type": "hid", "report": 1, "byte": 0, "bit": 2},
     "encoding": "button"},
    {"action": "deck.jog", "target": 0, "control": {"type": "hid", "report": 1, "byte": 4, "size": 8},
     "encoding": "counter"},
    {"action": "deck.tempo", "target": 0, "control": {"type": "hid", "report": 1, "byte": 6, "size": 12}}
  ],
  "lights": [
    {"action": "deck.play", "target": 0, "control": {"type": "hid", "report": 128, "byte": 3, "size": 8},
     "on": 127, "off": 0}
  ]
}
```

### The mapper and HID

`process_report()` reads one input report and gives the events of its fields. `feedback()` writes the HID lights into the buffers of the output reports. `take_reports()` gives the output reports that changed. `refresh_reports()` gives all output reports, for example after the device was connected again.

### HID devices

`make_system_hid_backend()` gives the HID back end of the operating system:

| System | Back end | Device identifier |
| --- | --- | --- |
| Linux | The hidraw device files (`/dev/hidrawN`). The IDs and the name come from `/sys/class/hidraw/hidrawN/device/uevent`, and the usage page from the report descriptor | `hidraw:hidrawN` |
| macOS | IOKit: an `IOHIDManager` finds the devices, and an `IOHIDDevice` reads and writes the reports. Each connection has a thread with a run loop | `iokit:` and the registry entry ID |
| Windows | SetupAPI and the HID API (`hid.dll`), with overlapped reads and writes | `winhid:` and the device path |
| Other | None: `devices()` gives `unsupported` | |

The name of a HID device is the product text, then the vendor ID and the product ID in lower-case hexadecimal, for example "DJ Controller (17cc:1710)". Thus the `device` text of a preset can be the product name or the IDs.

The system must let the application open the device:

- On Linux, a udev rule gives access to the hidraw device file. For example, in `/etc/udev/rules.d/70-deckcast.rules`: `KERNEL=="hidraw*", ATTRS{idVendor}=="17cc", MODE="0660", TAG+="uaccess"`.
- On macOS, the person must give the application Input Monitoring access in the system settings. Without it, `open()` gives `conflict`.

`open()` gives `conflict` when the system refuses access or another program has the device, and `not_found` when the device was removed.

## The hub

`ControllerHub` finds the controllers, opens them with their presets and connects them to the application. Make it with `ControllerHub::make()`, a MIDI back end, a HID back end and the presets. One of the two back ends can be null.

The hub opens a HID device only when a HID preset matches its name and its usage page. Thus it does not open keyboards, mice or other HID devices. MIDI ports use only the presets with MIDI controls. MIDI learn is for MIDI controllers only: the hub ignores HID reports while it learns.

1. Call `scan()` from time to time, for example every 2 seconds. It closes the controllers that were removed or that failed, and opens the new ones. A new controller gets the preset with the longest matching `device` text (see `choose_preset()`). The hub also opens the paired output for the lights. `scan()` gives the changes.
2. Call `take_events()` from the thread of the application, for example once per frame. It gives the events of all controllers since the last call. Each event has the identifier of its input port. When the application does not take the events, the hub keeps at most `max_events` (4096 by default) and drops the oldest.
3. Call `feedback()` when a state of the application changes, and `set_value()` when a value changes. The hub sends them to all controllers. It also keeps them: a controller that is connected later, or again, gets them and sets its lights.

A controller with no matching preset does not open, except with `open_unmatched`. Then it opens with no preset, for MIDI learn:

1. `start_learn()` starts MIDI learn. The controllers give no events while it runs. The first controller that sends a channel message is the controller that the hub learns from.
2. `learn_result()` gives the control when the learner is sure. `finish_learn()` stops and gives the best guess.
3. `set_preset()` gives an open controller a new preset, for example with the learned control.

All functions of the hub are thread safe. The receivers of the back ends lock the hub for each part of the MIDI stream and for each HID report.

## MIDI clock

MIDI clock has 24 pulses (F8) for each quarter note. Start (FA), continue (FB) and stop (FC) control the transport. Song position (F2) gives the position in sixteenth notes.

`ClockFollower` follows the clock of another device. Give it each clock, start, continue, stop and song position message, with the time when it came (nanoseconds of a steady clock).

- `tempo()` gives the tempo in beats per minute. It is the slope of a line through the times of the last 48 pulses (the window), so the jitter of each pulse has little effect. It needs 6 pulses. A gap of more than 1 second starts the measurement again.
- `running()` tells if the transport runs.
- `position()` gives the position in pulses, and `beats()` in quarter notes. The position moves only while the transport runs. As MIDI 1.0 specifies, the first pulse after start or continue is at the position itself, and the next pulses move it.

`ClockGenerator` makes the clock of the application:

1. `begin()` starts the pulses at a time. The pulses also run while the transport is stopped, because most devices expect this.
2. Call `advance()` often, for example every millisecond or in each audio buffer. It gives the pulses that are due, each with its exact time. Each time is the start time plus a whole number of intervals, so the pulses do not drift. After a pause of more than one beat, it skips the old pulses.
3. `start()` and `continue_from()` give the transport messages at the time of the next pulse. `stop()` gives a stop message.
4. `set_tempo()` changes the tempo (20 to 999 beats per minute). The next pulse comes one new interval after the last pulse.

## MIDI time code

`TimeCodeReader` reads MIDI time code:

- `quarter_frame()` reads the quarter frame messages (F1). Eight pieces give one position. The position is the time of the first piece, so the reader adds two frames. The reader uses only a full forward sequence that starts at piece 0.
- `full_frame()` reads the data of a full frame message (F0 7F id 01 01 hh mm ss ff F7).

`time_code_seconds()` gives the time of a position. For 29.97 drop frame, it removes frames 0 and 1 of each minute that is not a multiple of 10.

## Light output

`LightOutput` sends light values to lamps. DMX512 has universes with 512 channels each, and a `DmxFrame` has the values of one universe. A `LightPort` is the way to the lamps. There are two ports: a USB interface and Art-Net.

```cpp
dc::control::LightOutput lights(dc::control::make_usb_dmx_port());
lights.start();
dc::control::DmxFrame frame{};
frame[0] = 255;  // DMX channel 1.
lights.set_frame(0, frame);
```

- **Times.** A thread sends a change immediately, but not more than 40 frames each second. It sends a frame with no change again after 800 ms. The program can thus set the same frame as often as it wants.
- **Blackout.** `set_blackout()` sends the dark frames, which are 0 at first. Set the dark frame for moving heads, or they turn to position 0 in the dark. The changes during a blackout are kept.
- **Reconnect.** After a failure the output closes the port and tries again each 2 seconds. `status()` gives the state, the devices, and a message for the user.
- **One program at a time.** `stop()` closes the port and sends nothing. The lamps keep their light until the next program starts its output.

### USB interface

`make_usb_dmx_port()` uses interfaces with the messages of the ENTTEC DMX USB Pro. Other products use the same messages. The interface is a serial port and sends one universe.

The search uses only ports with the USB IDs 0403:6001, which many other devices also have. Thus the port asks for the parameters of the interface, and a device that does not answer is not used. The search asks such a device only one time while it is connected. For an interface with a different USB chip, give the path of its serial port.

Interfaces with no processor, for example the ENTTEC Open DMX USB, do not answer and are not supported.

| System | Serial ports | Path |
| --- | --- | --- |
| Linux | The `ttyUSB` and `ttyACM` files. The names come from `/sys/class/tty`. The user must be in the group of the serial ports (`dialout` or `uucp`) | `/dev/ttyUSB0` |
| macOS | The callout files that IOKit gives | `/dev/cu.` and a name |
| Windows | The COM ports that SetupAPI gives | `COM3` |
| Other | None: the functions give `unsupported` | |

### Art-Net

`make_art_net_port()` sends UDP messages to port 6454. Each frame after the first one uses the next universe number.

- **Search.** With no address, the port asks each network of the computer every 2.7 seconds. It sends a universe only to the nodes that use it. A node that does not answer for 8.4 seconds is gone.
- **Address.** With an address, the port always sends to this node. Use this for a node that does not answer.
- **Universe.** The first universe is 0 at first, because many nodes have this value when they are new. The Art-Net specification does not recommend 0. When a node uses a different universe, `status()` tells its number.
- **Limits.** The port does not answer the questions of other controllers, because the answer needs a product code from Artistic Licence. It does not use sACN (E1.31), RDM or ArtSync.

Art-Net™ Designed by and Copyright Artistic Licence. The user guide of a program that uses Art-Net must have this line.

## Tests

The MIDI tests read channel messages, running status, real-time bytes in other messages, system common messages, bytes with no status and system exclusive data. They encode messages of each type and read them back.

The preset tests read and write a preset with each kind of control, and check each error and each conflict. They check the choice of a preset for a device name.

The Serato import tests read a preset that the tests write, with buttons, toggles, slots, lights, repeated controls and the parts that the importer skips. They check the options, text that is not a preset, and the import of a folder.

The rekordbox import tests read mapping files that the tests write, with each type, deck columns with channels and with messages, rows with no deck values, lights with a range, settings, spacers, and rows that the importer skips. They check the options, text that is not a mapping file, and the import of a folder.

The mapper tests check momentary and toggle buttons, absolute values of each kind, the three encoder encodings, NRPN with increment and decrement, momentary and toggle layers, soft takeover (crossing, the threshold, and a value that does not change), and lights.

The learn tests check notes, pitch bend, buttons, faders, the three encoder encodings, 14-bit controls and NRPN.

The clock tests follow a clock with a random jitter of up to 1 ms, a tempo change and a gap. They check the transport and the song position. They make one minute of clock at 174 beats per minute with calls at times that are not pulse times, and a follower reads the same tempo. They check a tempo change, a long pause, quarter frames with the carry of drop frame time code, full frames and the times of positions.

The HID tests read and write fields over byte boundaries, signed fields, report descriptors and device names. They check HID presets and their errors, buttons, absolute fields, jog counters that wrap, HID modifiers and HID lights in output reports. A HID back end in memory checks that the hub opens only the devices with a matching HID preset, sends the output reports, and continues when a device refuses access.

On Linux, the hidraw tests use a folder of their own in place of `/sys/class/hidraw`, with uevent files and report descriptors. A FIFO stands in for a device file and gives reports with a report ID.

The hub tests use a back end in memory. They check the choice of the preset, the paired output, the system ports, messages in two parts, the lights, a removed device, a busy device, a failed device that opens again with its lights, MIDI learn, a new preset and the event limit. The device tests check the device names and the pairs of ports.

On Linux, the raw MIDI tests use folders of their own in place of `/dev/snd` and `/proc/asound`. They check the list of ports, the names and the directions. A FIFO stands in for a device file: bytes that the output writes come to the input, and the input stops when the writer closes. CI builds the macOS and Windows back ends (MIDI, HID and serial ports), but it has no devices to test them with.

The light output tests use a light port in memory and give the times to `step()`. They check the frame times, the blackout, the reconnect, a device that comes later, the stop, and the thread with fast changes. The USB interface tests check the bytes of the messages, a reader that gets one byte at a time with noise, and the search. The Art-Net tests check the bytes of the messages. They use a node inside the computer for the search, a node that goes away, a different universe and a fixed address. On Linux, a pseudo-terminal stands in for the USB interface.

## Benchmarks

`dc_control_bench` measures the parse and the mapping of 1000 messages of a controller with 4 decks and 196 bindings (`BM_MapMessages`), the light messages of 4 decks (`BM_Feedback`), one frame of the light output (`BM_LightFrame`), and the messages of a frame for Art-Net and for the USB interface (`BM_LightMessages`).

Results on the development container (GCC, Release): about 5 million messages each second, and 1.2 µs for the lights of 4 decks. A light frame of 4 universes needs 0.12 µs, and the messages of one universe need 0.02 µs. The output sends at most 40 frames each second.

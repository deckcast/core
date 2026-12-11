# dc_fx

`dc_fx` is layer 3 of core. It has the DJ effects and the effect unit that holds them. It uses `dc_base` only. It needs no third-party library.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/fx/effect.hpp` | `ProcessSpec`, `ParamInfo`, `BeatClock`, the `Effect` base class, `make_effect`, `to_string` and `parse_effect_kind` |
| `deckcast/fx/effects.hpp` | `Filter`, `Echo`, `Reverb`, `Flanger`, `Phaser`, `Gate`, `Bitcrusher` and `BeatRoll` |
| `deckcast/fx/unit.hpp` | `FxUnit`: a chain of up to four effects |

## Real-time use

1. Make the effect or the unit on a thread that is not the audio thread.
2. Call `prepare()` on that thread. `prepare()` allocates the delay lines and the buffers.
3. Give the object to the audio thread.
4. On the audio thread, call `process()`, `set_param()`, `set_tempo()`, `sync_beat()`, `reset()`, `set_enabled()` and `set_mix()`.

These audio-thread functions do not allocate, lock or do I/O. The test `FxRealtime.NoAllocationInProcess` checks this.

The functions are not thread-safe. Do not call them from the user interface thread. Send the changes to the audio thread through a queue (for example `dc::RingBuffer`), and apply them before `process()`.

Use `dc::dsp::DenormalGuard` on the audio thread. The reverb and the feedback loops make very small numbers when the audio fades out.

## Audio layout

`process()` uses interleaved `float` samples, 1 channel (mono) or 2 channels (stereo). The span holds `frames × channels` samples. A block can have any size.

An effect does not change audio in these conditions:

- `prepare()` was not called, or it failed.
- The channel count of the audio is not the channel count of `prepare()`.

## Parameters

Each effect has a list of parameters. `params()` gives the list. Each `ParamInfo` has:

| Field | Meaning |
| --- | --- |
| `id` | A stable identifier, for presets and controller mappings |
| `name` | The English name for people |
| `min`, `max` | The range |
| `initial` | The value of a new effect |
| `unit` | The unit, for display: ratio, beats, milliseconds, bits, toggle or pattern |
| `integer` | True when only whole numbers are valid |

`set_param(index, value)` clamps the value to the range. It rounds the value of an integer parameter. It ignores an index that is not valid and a value that is not finite. Each effect class has an enum with its parameter indexes, for example `Echo::feedback`. `find_param("feedback")` gives the index from the identifier.

The effects smooth the changes of levels, times and positions, so a change does not click.

## Tempo and the beat grid

Each effect has a `BeatClock`. The clock has the tempo and the beat position of the next frame. `process()` moves the clock forward.

- Call `set_tempo(bpm)` when the tempo of the deck changes.
- Call `sync_beat(beat)` to lock the effect to the beat grid of the deck. For example, call it before each block with the beat position of the first frame.

The echo time, the flanger and phaser sweeps, the gate pattern and the beat roll length use beats. When the tempo changes, they change with it.

## The effects

| Effect | Parameters (initial value) | Result |
| --- | --- | --- |
| `Filter` | `position` -1 to 1 (0), `resonance` 0 to 1 (0.3) | One knob. -1 is a low-pass filter at 50 Hz. 1 is a high-pass filter at 8 kHz. 0 passes the audio with no change |
| `Echo` | `beats` 1/16 to 4 (3/4), `feedback` 0 to 0.95 (0.5), `wet` 0 to 1 (0.5), `tone` -1 to 1 (0), `ping_pong` (off), `send` 0 to 1 (1) | Repeats the audio on the beat. Each repeat goes through the tone filter |
| `Reverb` | `size` (0.6), `damping` (0.5), `width` (1), `wet` (0.3), `send` (1), all 0 to 1 | A room reverb |
| `Flanger` | `rate` 1 to 32 beats (8), `depth` 0 to 1 (0.7), `feedback` -0.95 to 0.95 (0.5), `mix` 0 to 1 (0.5) | A short delay from 0.5 ms to 5 ms that the LFO moves |
| `Phaser` | `rate` 1 to 32 beats (4), `depth` 0 to 1 (0.8), `feedback` 0 to 0.9 (0.5), `stages` 2 to 12 (6), `mix` 0 to 1 (0.5) | All-pass stages that the LFO sweeps from 150 Hz to 6 kHz |
| `Gate` | `step` 1/16 to 1 beat (1/4), `duty` 0.05 to 1 (0.5), `depth` 0 to 1 (1), `smooth` 0.5 to 20 ms (3), `pattern` (all 16 steps open) | Cuts the audio on a 16-step pattern |
| `Bitcrusher` | `bits` 1 to 24 (8), `downsample` 1 to 64 (4), `mix` 0 to 1 (1) | Fewer bits and a lower sample rate |
| `BeatRoll` | `beats` 1/32 to 4 (1/4), `active` (off) | Repeats a slice of the audio while it is active |

### Filter

The filter is a state-variable filter. It stays stable when its frequency changes on each sample. The cutoff moves on an exponential curve. Near the centre (±0.05), the output is a crossfade to the dry audio. Thus a move from low-pass to high-pass does not click.

### Echo

The echo keeps the dry audio and adds the repeats at the `wet` level.

- When the time changes, the delay moves smoothly to the new time, as a tape echo does.
- `tone` below 0 makes the repeats darker. `tone` above 0 makes the repeats thinner.
- With `ping_pong` on, the repeats move from the left channel to the right channel and back.
- A soft limit in the feedback loop stops the loop from growing above full scale.
- The longest delay is 8 seconds.

To let the echoes continue after a transition ("spill-over"), set `send` to 0 and keep the effect on. The effect does not repeat new audio, and the old repeats decay.

### Reverb

The reverb follows the public-domain Freeverb design by Jezar at Dreampoint: eight comb filters and four all-pass filters for each channel. The delay lengths are scaled to the sample rate. The reverb keeps the dry audio and adds the reverb at the `wet` level. `send` works as it does for the echo.

### Flanger and phaser

The LFO phase comes from the beat position. Thus the sweep starts on the beat and stays on the beat. The right channel is a quarter cycle after the left channel. `mix` is the proportion of the wet signal: at 0.5, the notches are deepest.

### Gate

The gate divides the beats into steps of `step` beats. A pattern of 16 steps repeats. Bit 0 of `pattern` is the first step. A step with bit 1 is open for the first `duty` part of the step. All other times are closed. A closed time cuts the audio by `depth`. `smooth` sets the edge time.

`gain_at(beat)` gives the gain of a beat position with no smoothing. Use it to show the pattern.

### Bitcrusher

The bitcrusher holds each sample for `downsample` frames, and rounds it to `bits` bits. The input is clamped to -1 to 1 first.

### Beat roll

Start the roll on a beat: set `active` to 1. The roll records the audio from that frame.

1. The first pass plays the live audio and records it.
2. After `beats` beats, the roll plays the slice again from its start, and continues to repeat it.
3. Set `active` to 0 to stop. The output returns to the live audio in a ramp of 3 ms.

A crossfade of 2 ms at the loop point prevents clicks. A longer slice takes effect at once and continues with the recorded audio. A shorter slice takes effect at the next loop point. The longest slice is 8 seconds.

The roll does not move the deck. The deck continues to play under the roll, so the track continues from the correct position when the roll stops ("slip" mode).

## The effect unit

`FxUnit` holds a chain of up to four effects for one deck or one bus.

1. Call `add()` for each effect. A new effect is off.
2. Call `prepare()`. `add()` after `prepare()` prepares the new effect at once.
3. Call `set_enabled(slot, true)` to switch an effect on. The change is a crossfade of 10 ms.
4. Call `set_mix()` for the dry/wet mix of the full chain.

An effect that is off uses no processing time: only its beat clock moves. When an effect is fully off, the unit clears its state, so the effect starts clean the next time. `set_tempo()` and `sync_beat()` go to all effects. The unit divides a block that is larger than `max_frames` into smaller blocks.

## Example

```cpp
#include <deckcast/fx/effects.hpp>
#include <deckcast/fx/unit.hpp>

// On the user interface thread.
dc::fx::FxUnit unit;
auto filter = unit.add(std::make_unique<dc::fx::Filter>());
auto echo = unit.add(std::make_unique<dc::fx::Echo>());
if (!unit.prepare({48000.0, 512, 2}).ok()) { /* report the error */ }

// On the audio thread, for each block.
unit.set_tempo(deck_bpm);
unit.sync_beat(deck_beat);
unit.set_enabled(echo.value(), echo_button);
unit.effect(filter.value())->set_param(dc::fx::Filter::position, filter_knob);
unit.process(block, 2);
```

## Performance

The benchmark `dc_fx_bench` measures each effect on stereo blocks of 256 frames at 48 kHz. Each run gets fresh input, so the buffers do not decay to denormals. These are the values of a GCC Release build on one x86-64 core of a Linux container:

| Benchmark | Time for 256 frames | Part of the block time (5.3 ms) |
| --- | --- | --- |
| Filter | 2.5 µs | 0.05 % |
| Echo | 4.1 µs | 0.08 % |
| Reverb | 14 µs | 0.3 % |
| Flanger | 17 µs | 0.3 % |
| Phaser (6 stages) | 35 µs | 0.7 % |
| Gate | 1.9 µs | 0.04 % |
| Bitcrusher | 1.7 µs | 0.03 % |
| Beat roll | 0.8 µs | 0.02 % |
| Unit: filter, echo, reverb and flanger, all on | 34 µs | 0.6 % |

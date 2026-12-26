# dc_audio

`dc_audio` is layer 2 of core. It plays audio on playback devices and gets audio from capture devices. It uses `dc_base`, `dc_dsp` and `dc_formats`. When `DC_WITH_FFMPEG=ON`, it also uses `dc_media` to play files. miniaudio is a private dependency: the public headers do not include `miniaudio.h`.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/audio/source.hpp` | `AudioSource`: the interface for all objects that make audio |
| `deckcast/audio/sink.hpp` | `AudioSink`: the interface for all objects that take audio from an input |
| `deckcast/audio/device.hpp` | `AudioDevice`: the base of the output and the input. `DeviceConfig`, `Backend`, `Latency` and `DeviceInfo` |
| `deckcast/audio/output.hpp` | `AudioOutput`, `OutputConfig` and `list_playback_devices` |
| `deckcast/audio/input.hpp` | `AudioInput`, `InputConfig` and `list_capture_devices`: microphones and line inputs |
| `deckcast/audio/input_buffer.hpp` | `InputBuffer` and `InputBufferConfig`: moves the audio of an input to an output with a different clock |
| `deckcast/audio/player.hpp` | `Player` and `PlayerConfig`: plays one file or one block of audio |
| `deckcast/audio/mixer.hpp` | `Mixer`: adds the audio of up to 16 sources |
| `deckcast/audio/frame_reader.hpp` | `FrameReader`: the interface that the player reads, and `PcmReader` for audio in memory |
| `deckcast/audio/file_reader.hpp` | `open_file_reader`: a `FrameReader` for files. `open_file_reader_in_memory` and `open_memory_reader`: a `FrameReader` for a file in memory, which plays when its drive is removed (see [specs/removable-drives.md](../specs/removable-drives.md)). Only in builds with FFmpeg (`DC_AUDIO_WITH_MEDIA` is defined) |

## Threads

There are three threads:

1. The control thread (for example the UI thread) calls `load`, `play`, `pause`, `seek`, `Mixer::add` and `Mixer::remove`.
2. The loader thread of each `Player` reads the audio before it is needed. It sends blocks to the audio thread through a `dc::RingBuffer`.
3. The audio thread of the device calls `AudioSource::render`.

`render` must not allocate, lock, wait or do I/O. `Player::render` and `Mixer::render` obey this rule. The test `AudioRealtime.NoAllocationInRender` proves it with `dc::testing::AllocGuard`.

## Output

`AudioOutput::open` opens a playback device for one `AudioSource`. `start` starts the audio thread. `stop` stops it. When `stop` returns, `render` is not called.

miniaudio selects the platform API: WASAPI, DirectSound or WinMM on Windows, Core Audio on macOS, and PulseAudio, ALSA or JACK on Linux. `Backend::null` uses no device: a thread asks for audio at the device rate. The tests use it.

- `OutputConfig::device_id` is a `DeviceInfo::id` from `list_playback_devices`. Empty selects the default device.
- `OutputConfig::sample_rate` and `channels` are the format of the source. When the device has a different format, miniaudio converts the audio.
- `OutputConfig::period_frames` is the number of frames in each `render` call. The default is 256. 0 lets the audio API select it.
- `OutputConfig::periods` is the number of periods in the device buffer. 0 lets the audio API select it.
- `OutputConfig::latency` is `Latency::low` (small buffers, for DJ decks) or `Latency::safe` (larger buffers, for players and radio). The audio API uses it when it selects the sizes. Use `safe` on slow systems and on remote-desktop or network audio, which cannot keep up with small buffers.
- The audio callback flushes denormal floats to zero with `dc::dsp::DenormalGuard`, so that silence does not make the CPU slow.

## Input

`AudioInput::open` opens a capture device for one `AudioSink`. The audio thread of the device calls `capture`, which must not allocate, lock, wait or do I/O. `InputConfig` has the same values as `OutputConfig`. The `id` comes from `list_capture_devices`. The operating system can ask the person for permission to use the microphone. Without the permission, the device does not open or it gives silence. On macOS, the app bundle must tell the reason, or the system stops the program: call `dc_use_microphone(<target> "<reason>")` in CMake.

Each device has its own clock, so an input and an output are never equally fast. `InputBuffer` is the sink of the input and the source of the output:

- It takes 1 or 2 channels of the device, from `first_channel`. Thus one sound card can have many microphones.
- It starts when it has `target_frames`. This is the latency that it adds.
- It measures the mean fill level and changes the speed by at most 0.3 %. The interpolation is cubic.
- When the input stops, it fades to silence. It starts again when it has the target length. `underruns` counts these gaps.
- When it has more than 4 times the target, it removes the old audio. `overruns` counts these events.

A stereo block of 480 frames uses 3.4 µs on the benchmark computer (`BM_InputBuffer`).

## Player

`Player` plays one `FrameReader`.

- `load` replaces the audio and moves to frame 0. The sample rate of the reader must be the same as `PlayerConfig::sample_rate`. A mono reader plays on all channels.
- `play` and `pause` start and stop the audio. `pause` keeps the position.
- `seek` moves to a frame. Audio from the new frame starts when the loader has read it. The first frame after the seek is exactly the target frame.
- `position`, `length` and `ended` give the state for the UI.
- `set_gain` changes the gain with a ramp of 64 frames, to prevent clicks.
- `wait_until_buffered` waits until the buffer is full after `load` or `seek`.
- `buffered_frames` and `capacity_frames` give the buffer level, for a buffer display.
- `underruns` counts the times that the audio thread needed audio that the loader did not have.
- `last_error` gives the last read error of the loader thread.

Each `load` and `seek` starts a new epoch. Each block in the ring buffer has the epoch of the load or seek that it is for. The audio thread discards blocks of old epochs. Thus a seek does not need a lock.

## Mixer

`Mixer` adds the audio of up to 16 sources. `add` and `remove` are lock-free for the audio thread. When `remove` returns, the audio thread does not use the source, so the caller can destroy it.

## Example

`examples/play/main.cpp` builds `dc_play` (option `DC_BUILD_EXAMPLES`, with FFmpeg):

```sh
dc_play --list
dc_play [--low-latency] [--period <frames>] song.flac [device-id]
```

`dc_play` uses `Latency::safe` and lets the API select the period, unless you give `--low-latency` or `--period`. The progress line shows the underrun count. A count above 0 means that the loader thread was too slow. Stutter with a count of 0 comes from the device or the audio server.

## Licence

miniaudio is public domain (Unlicense) or MIT No Attribution. Both permit the GPL build and the commercial build.

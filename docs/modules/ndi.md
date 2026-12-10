# dc_ndi

`dc_ndi` is layer 3 of core. It sends and receives NDI® sources: audio, video and metadata on the local network. It uses `dc_base`. NDI® is a registered trademark of Vizrt NDI AB.

The build option `DC_WITH_NDI` is OFF by default. The presets set it ON. The build needs no NDI file: `dc_ndi` loads the NDI runtime library when the program runs. Core contains no NDI binary.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/ndi/runtime.hpp` | `load_runtime`, `runtime_candidates`, `Runtime`, `Sender`, `Finder`, `Receiver`, the frame types and the settings |
| `deckcast/ndi/output.hpp` | `ProgramOutput`: the program of an application as one NDI source |
| `deckcast/ndi/input.hpp` | `ProgramInput`: one NDI source in the layouts of core |
| `deckcast/ndi/metadata.hpp` | `NowPlaying`, `now_playing_xml`, `parse_now_playing` and `escape_xml` |
| `deckcast/ndi/convert.hpp` | `deinterleave`, `interleave`, `to_argb` and `frame_from_argb` |

## The runtime

`load_runtime()` loads the NDI runtime library, finds its functions, and starts NDI. Without a path, it tries the paths of `runtime_candidates()` in this order:

1. The folder in the environment variable `NDI_RUNTIME_DIR_V6`. The NDI Runtime installer sets this variable on Windows.
2. On macOS, the standard folders of the NDI installer.
3. The plain file name, so that the system search path applies.

| Platform | File name |
| --- | --- |
| Windows, 64-bit | `Processing.NDI.Lib.x64.dll` |
| Windows, 32-bit | `Processing.NDI.Lib.x86.dll` |
| macOS | `libndi.dylib` |
| Linux | `libndi.so.6` |

`load_runtime()` gives these errors:

| Code | Cause |
| --- | --- |
| `not_found` | No library loads. Tell the user to install the NDI Runtime from <https://ndi.video/tools/>. |
| `unsupported` | The library has no function that `dc_ndi` needs (the runtime is older than NDI 6), or the CPU cannot run NDI. |
| `io` | NDI did not start. |

The library stays loaded until the process ends. A second call with the same path does not load it again.

`Runtime` makes the three NDI objects:

- `Sender` sends video frames, audio blocks and metadata as one source. It also gives the number of connected receivers and the tally state.
- `Finder` finds the sources on the network. `wait()` waits for a change in the list. `sources()` gives the list.
- `Receiver` connects to one source. `capture()` waits for one item: a video frame, an audio block or a metadata text. The item stays valid until the next `capture()` or `release()`.

The frames use the layouts of NDI. Video is BGRA, BGRX, RGBA, RGBX, UYVY or UYVA. Audio is 32-bit float with one plane for each channel. Timecodes are in units of 100 ns. `synthesize_timecode` tells NDI to make the timecode from its clock.

## Program output

`ProgramOutput` sends the program of a DeckCast application:

- `send_audio()` takes interleaved samples (L R L R ...), the layout of `dc_audio`, and sends them as planes.
- `send_picture()` takes pixels as 0xAARRGGBB values, the layout of `dc::ui::SoftwareSurface::pixels()`. On a little-endian CPU it sends the pixels without a copy. With `alpha` false, receivers show the picture as opaque.
- `set_now_playing()` sends the track that plays now. Receivers that connect later also get it.

The output clocks the video: `send_picture()` waits for the frame time. Call it from a video thread, not from the audio thread or the UI thread. The output does not clock the audio. `send_audio()` does not wait, but NDI can allocate memory and lock in it. Do not call it from the audio callback. Write the samples into a `dc::RingBuffer` in the callback, and read and send them on a normal thread.

An output without video sets `clock_video` to false.

## Program input

`ProgramInput` receives one source. `poll()` waits for one item and converts it:

- Video becomes 0xAARRGGBB pixels in `video()`. The input asks NDI for BGRA or BGRX. It can also convert RGBA, RGBX, UYVY and UYVA. `unconverted_frames()` counts the frames in other layouts.
- Audio becomes interleaved samples in `audio()`, at the sample rate of the source. Resample it if the rate is not the rate of the mixer.
- Metadata goes into `metadata()`. When the text has a `deckcast_now_playing` element, `now_playing()` has the track.

`Bandwidth::audio_only` stops the video. Use it for an audio-only input. Call the functions of one input from one thread.

## Now-playing metadata

The now-playing metadata is one XML element:

```xml
<deckcast_now_playing title="..." artist="..." album="..." duration_ms="215000" position_ms="1000" artwork_url="..."/>
```

`album` and `artwork_url` are not written when they are empty. `parse_now_playing()` finds the element anywhere in the text, also inside `<ndi_metadata_group>`. It reads the five XML entities and numeric character references.

## OBS

OBS Studio can receive and send NDI through the DistroAV plugin. A DeckCast program output is then a source in OBS, and the program of OBS can be a `ProgramInput`.

## Tests

The tests use a fake table of NDI functions. They do not need the NDI runtime or a network. They check the settings that go to NDI, the strides, the metadata lengths, the release of each captured item, and the conversions.

## Licence

The NDI SDK is royalty-free for commercial products, but it is not open source. `src/ndi_api.hpp` declares the part of the NDI C API that `dc_ndi` uses. These declarations follow the NDI SDK headers, which have the MIT licence. Read [licensing.md](../licensing.md) before a release with NDI.

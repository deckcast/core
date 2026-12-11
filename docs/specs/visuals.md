# Visual output specification

Status: draft. Nothing in this document is implemented. Phases V1 to V7 are planned (section 15).

This document specifies the visual output of Floor, Vox and Air. The visual output is one picture that a program sends to a screen, a projector, an NDI receiver or OBS Studio. The picture is a stack of layers. Some layers are web pages that react to the audio, like MilkDrop but in HTML, CSS and JavaScript. Other layers play MilkDrop presets. The planned library `dc_visual` implements this specification.

## 1 Scope

### 1.1 Problems to solve

1. A club, a karaoke venue and a video-radio studio each need a picture that moves with the music. Today each DeckCast program can send only its `dc_ui` window picture (through `dc_ndi`).
2. Designers know HTML, CSS, JavaScript, Canvas, WebGL and WebGPU. They do not know C++. They must be able to make a visual without a build of DeckCast.
3. Many users have MilkDrop presets (`.milk` files). They want to use them in DeckCast.
4. A visual needs exact audio data: levels, spectrum, waveform, beat and tempo. A web page cannot get the audio of the DeckCast mixer by itself.
5. Floor, Vox and Air must not each write their own layer system.
6. Core has a GPL build and a commercial build. Each engine that this specification uses must have a licence that permits both builds, or it must be optional (section 13).

### 1.2 Goals

1. One layer model for the three programs: an ordered stack of layers, with opacity, blend mode, position, size and crop for each layer.
2. Layer types for color, image, `dc_ui` widgets, web pages (browser layers), MilkDrop presets, FFGL plugins and NDI inputs.
3. One set of audio features for all layers, made from the program audio, at the frame rate of the output.
4. A JavaScript API (`window.deckcast`) that gives the audio features, the now-playing data and the parameters of the layer to a web page.
5. A visual package format (`.dcvis`) that holds a web visual and its files, so that users can share visuals.
6. MilkDrop presets through libprojectM, and through butterchurn in a browser layer.
7. FFGL (FreeFrame GL) plugins as sources, as effects on a layer or on the output, and as transitions between scenes (section 11).
8. Outputs to a full-screen window on a display, to NDI and to OBS Studio (through NDI and `dc_obs`).
9. Scenes (saved layer stacks) and transitions between scenes.
10. Control of layer parameters from the UI, from MIDI (`dc_control`) and from the program logic.
11. Benchmarks for the audio feature path and for the compositor.
12. Crowd displays of Vox (lyrics, singer rotation, requests) as browser packages, so that each install can change and theme them (section 17).
13. Theme packages that change the look of all display packages of an install, without a change to the display packages.

### 1.3 Non-goals

1. A full VJ program. DeckCast does not replace Resolume, TouchDesigner or similar programs. It sends its picture to them through NDI.
2. Video playback of music videos. Video decode is a separate part of `dc_media`. When it exists, a video layer uses it (section 4.9).
3. A visual editor for web visuals. Designers use their own editor and browser tools.
4. Audio from web pages. The browser layer does not play audio into the mixer.
5. Remote web content by default. A browser layer shows local packages. Remote URLs are an option that is OFF by default (section 12).

## 2 Terms

| Term | Meaning |
| --- | --- |
| Visual output | The picture that a program makes for screens and receivers. It is separate from the `dc_ui` control window. |
| Layer | One picture source in the stack: a color, an image, a widget tree, a web page, a MilkDrop preset or an NDI input. |
| Stack | The ordered list of layers of one output. Layer 0 is at the bottom. |
| Scene | A saved stack with its parameter values. |
| Compositor | The code that draws the layers of a stack into one frame. |
| Frame | One picture of the output, at the output size and frame rate. |
| Audio features | The data about the audio that layers use: levels, bands, spectrum, waveform, beat, tempo and loudness (section 5). |
| Feature tap | The point in the audio graph where the visual output gets its audio. |
| Browser layer | A layer that shows a web page with an embedded browser engine. |
| Browser engine | The library that renders HTML, CSS and JavaScript: CEF in the first version (section 13). |
| Visual package | A `.dcvis` file or folder that holds one web visual: a manifest, an HTML entry page and its files (section 7). |
| Package kind | `visual` (an audio-reactive picture), `display` (a screen with program data, for example the Vox lyrics) or `theme` (colors, fonts and pictures for the display packages). |
| Crowd display | A screen that the audience sees in a Vox venue: lyrics, the singer rotation, the request QR code and messages. |
| Theme | The colors, fonts, logos and backgrounds of one install or venue. |
| MilkDrop preset | A `.milk` file with the equations and shaders of one MilkDrop visual. |
| FFGL plugin | A shared library (`.dll` on Windows, `.bundle` on macOS, `.so` on Linux) that follows the FreeFrame GL 2 interface. Resolume and other VJ programs use these plugins. |
| Effect | A plugin that changes a picture: it takes one input texture and gives one output texture. |
| Effect chain | The ordered list of effects of one layer or of one output. |
| Parameter | A named value of a layer that a user, a MIDI control or the program can change, for example "speed" or "hue". |
| Output target | Where a frame goes: a window on a display, an NDI sender, or memory for a test. |

## 3 Architecture

### 3.1 Libraries

```
                    Floor / Vox / Air
                           │
                    ┌──────┴──────┐
                    │  dc_visual  │  layer 4: layers, compositor, outputs
                    └──┬───┬───┬──┘
         ┌─────────────┘   │   └──────────────┐
      dc_ui           dc_ndi, dc_obs     plug-in modules (loaded at run time)
   (GL context,       (NDI output,       ├─ dc_visual_cef      browser layers
    widgets,           OBS control)      ├─ dc_visual_projectm MilkDrop layers
    images)                              └─ FFGL plugins       sources, effects, mixers
                           │
               dc_dsp (FFT, meters, loudness), dc_analysis (beat grid), dc_base
```

1. `dc_visual` is a new library in layer 4, beside `dc_ui`. It can use `dc_ui` and the libraries of layers 1 to 3. Rule 4 of [architecture.md](../architecture.md) does not change: `dc_ui` still uses only `dc_base`.
2. The audio feature code (section 5) is in `dc_visual`, in its own source folder `src/features/`. It uses only `dc_base` and `dc_dsp`, so that a later move to layer 3 is easy.
3. The browser engine and libprojectM are in two plug-in modules. `dc_visual` loads each module when the program runs, as `dc_ndi` loads the NDI runtime. When a module is not installed, the program runs. It shows the layer as "not available".
4. The public headers of `dc_visual` do not include CEF, libprojectM or FFGL headers.
5. The FFGL host is in `dc_visual` (`src/ffgl/`), behind the build option `DC_WITH_FFGL`. It needs no library. It loads each FFGL plugin when the program runs (section 11).

### 3.2 Threads

```
audio callback ──write──▶ RingBuffer ──read──▶ visual thread ──▶ outputs
 (dc_audio)               (lock-free)          features, layers,  window, NDI
                                               compositor
                                   ▲
                                   │ commands (lock-free queue)
                                UI thread
```

1. The audio callback writes the samples of the feature tap into a `dc::RingBuffer`. This is the only work in the audio callback. It does not allocate memory, lock a mutex or call the browser engine. Rule 5 of [architecture.md](../architecture.md) applies.
2. The visual thread reads the ring buffer once for each frame. It calculates the audio features, updates the layers, draws the frame and gives it to the outputs.
3. The output with the clock (the window with vsync, or the NDI sender with `clock_video`) sets the frame rate. Only one output has the clock.
4. The UI thread sends commands to the visual thread through a lock-free queue: add a layer, remove a layer, set a parameter, change the scene. The visual thread applies the commands at the start of a frame.
5. The browser engine has its own processes and threads. Section 9 tells how frames and features cross between them and the visual thread.

### 3.3 Latency alignment

The picture must show the audio that the audience hears now, not the audio that the program sends to the device now.

1. The feature tap is before the output device. The device adds its latency.
2. The visual thread reads the samples that are `audio_delay_ms` behind the newest sample. `audio_delay_ms` is the latency of the audio device minus the latency of the video path (`video_delay_ms`).
3. `video_delay_ms` is a setting of each output target. Its default is 2 frames for a window and 3 frames for NDI.
4. When `audio_delay_ms` is less than zero, the visual thread uses the newest samples. The program shows a warning in the settings: the picture is late.

## 4 Layers

### 4.1 Common fields

Each layer has these fields:

| Field | Type | Rule |
| --- | --- | --- |
| `id` | text | A UUID. It is unique in the scene. |
| `name` | text | A name for people. |
| `type` | text | `color`, `image`, `ui`, `browser`, `milkdrop`, `ffgl`, `ndi` or `video` (later). |
| `enabled` | bool | When false, the compositor does not draw the layer and the layer does not render. |
| `opacity` | float | 0 to 1. The default is 1. |
| `blend` | text | `normal`, `add`, `screen`, `multiply`, `overlay` or `lighten`. The default is `normal`. |
| `rect` | 4 floats | Position and size in the output, as a part of the output size (0 to 1). The default is the full output. |
| `fit` | text | `stretch`, `contain` or `cover`. It tells how the source picture fills `rect`. |
| `crop` | 4 floats | The part of the source picture to show, 0 to 1. The default is the full picture. |
| `render_size` | 2 integers or `auto` | The size in pixels that the source renders at. `auto` is the pixel size of `rect`. A smaller size makes a heavy layer faster. |
| `max_fps` | integer or `auto` | The highest frame rate of the source. `auto` is the output frame rate. The compositor draws the last source frame again when no new frame is ready. |
| `params` | map | Parameter values (section 6). |
| `effects` | list | The effect chain of the layer (section 11.4). The default is empty. |

The compositor uses premultiplied alpha. Each source gives premultiplied RGBA pixels. A layer with `opacity` 0 does not render, as when `enabled` is false.

### 4.2 Color

A solid color or a linear gradient. Use it as a background, or with `multiply` as a tint.

### 4.3 Image

A PNG or JPEG image from an asset (`dc_assets`) or a file. `dc_ui` decodes it with stb_image.

### 4.4 UI

A `dc_ui` widget tree that the program builds. Examples: a clock, a logo, and the fallback lyrics and rotation of Vox when the browser module is not installed (section 17.1). The layer renders the tree with a `SoftwareSurface`, or with the GPU renderer of `dc_ui` into a texture (phase V4). The widgets use the theme of the program. The background of the surface is transparent.

### 4.5 Browser

A web page from a visual package (section 7), shown with the browser engine (section 9). The page gets the audio features, the now-playing data and its parameters through `window.deckcast` (section 8). The page renders with a transparent background, so that layers below it show through.

### 4.6 MilkDrop

One MilkDrop preset, or a playlist of presets, shown with libprojectM (section 10). The layer feeds the audio of the feature tap to libprojectM.

### 4.7 FFGL

One FFGL source plugin, for example a generator of shapes, particles or text. Section 11 specifies the FFGL host.

### 4.8 NDI

One NDI source as a layer, through `dc::ndi::ProgramInput`. Examples: a camera, the output of a VJ program, or the program of OBS. The layer can key the source with its alpha channel.

### 4.9 Video (later)

A video file, when `dc_media` can decode video. This specification only reserves the type.

## 5 Audio features

### 5.1 Feature tap

Each output selects its feature tap:

| Tap | Floor | Vox | Air |
| --- | --- | --- | --- |
| `program` | The master mix | The singer and music mix | The on-air bus |
| `deck:<n>` | One deck, before the crossfader | One player | One player |
| `input:<n>` | A microphone or a line input | A singer microphone | A studio microphone |

The default is `program`. A browser layer can ask for more than one tap in its manifest (section 7). The tap gives 32-bit float stereo samples at the rate of the mixer.

### 5.2 Feature set

The visual thread calculates one `Features` record for each frame and each tap that a layer uses. The record has fixed sizes. It does not allocate memory.

| Field | Type | Rule |
| --- | --- | --- |
| `time_s` | double | The time of the frame, in seconds since the output started. |
| `dt_s` | float | The time since the last frame, in seconds. |
| `frame` | uint64 | The frame number. |
| `rms` | 2 floats | The RMS level of the left and right channels over the last frame, 0 to 1 (linear). |
| `peak` | 2 floats | The peak level with a 300 ms fall time, 0 to 1. |
| `loudness_m` | float | The momentary loudness (400 ms), in LUFS, from `dc_dsp`. |
| `bass`, `mid`, `treb` | float | The energy of three bands, relative to its 5 s mean. 1 is the mean. These are the MilkDrop values. |
| `bass_att`, `mid_att`, `treb_att` | float | The same values, smoothed with a time constant of 0.5 s. |
| `bands` | 8 floats | Eight octave bands from 40 Hz to 10 kHz, in dB, mapped from -60 dBFS (0) to 0 dBFS (1). |
| `spectrum` | 256 floats | The spectrum in 256 bins with log spacing from 20 Hz to 20 kHz, mapped as `bands`. |
| `waveform` | 2 × 1024 floats | The newest 1024 samples of each channel, -1 to 1. |
| `beat` | bool | True on the first frame after a beat. |
| `beat_phase` | float | 0 at a beat, up to 1 before the next beat. |
| `bar_phase` | float | 0 at the downbeat of a bar, up to 1 before the next downbeat. |
| `bpm` | float | The tempo. 0 when it is not known. |
| `beat_source` | enum | `grid`, `detected` or `none` (section 5.4). |
| `onset` | float | The spectral flux of the frame, 0 to 1. A high value is a new sound. |

The three MilkDrop bands use these ranges: bass 20 Hz to 250 Hz, mid 250 Hz to 4 kHz, treb 4 kHz to 20 kHz.

### 5.3 Calculation

1. Mix the tap to mono for the bands, the spectrum and the onset. Keep two channels for `rms`, `peak` and `waveform`.
2. Use `dc::dsp::RealFft` with 2048 points and a Hann window on the newest samples. The FFT size is fixed, so the frequency resolution does not change with the frame rate.
3. Map the FFT bins to the 256 spectrum bins and the 8 bands with tables. Make the tables once when the sample rate changes.
4. Smooth each spectrum bin with an attack of 10 ms and a release of 150 ms, so that the picture does not flicker.
5. Keep the work of one tap below 0.1 ms for each frame on the reference computer (section 14).

### 5.4 Beat and tempo

1. When the tap is one deck or one player, and the track has a beat grid (`dc_analysis`, `dc_library`), the beat comes from the grid and the play position. `beat_source` is `grid`. The beat is exact, also at a tempo change or a scratch.
2. When the tap is the program of Floor, the beat comes from the master deck of the sync logic. `beat_source` is `grid`.
3. In other cases (a microphone, a track with no grid, the on-air bus of Air), a beat detector finds the beats from the onset values and a tempo estimate. `beat_source` is `detected`.
4. When there is no beat, for example in speech, `beat_source` is `none`, `bpm` is 0 and `beat` is never true.

### 5.5 Program events

The features record has a list of the events of the frame. The program adds them. Examples:

| Program | Events |
| --- | --- |
| All | `track_start`, `track_end`, `now_playing` (title, artist, album, artwork, duration, position) |
| Floor | `deck_load`, `crossfader` (position), `cue`, `loop`, `sampler` |
| Vox | `singer_up` (name), `lyric_line` (text, start, end), `song_intro`, `song_outro` |
| Air | `segue`, `jingle`, `ad_break_start`, `ad_break_end`, `mic_open`, `mic_close` |

Events use the now-playing fields of `dc_ndi` (`NowPlaying`) where they are the same.

## 6 Parameters

1. Each layer type has parameters. A browser layer gets its parameters from its manifest (section 7). A MilkDrop layer has `preset`, `playlist`, `shuffle`, `preset_duration_s`, `soft_cut_s` and `beat_sensitivity`. The common fields of section 4.1 are parameters too.
2. A parameter has a type: `float` (with a range), `int`, `bool`, `color`, `choice`, `text` or `trigger`.
3. The program shows the parameters of the selected layer in a panel. `dc_ui` makes the controls from the types.
4. MIDI learn (`dc_control`) can map a control to a parameter. Example: a fader on a controller sets the opacity of a layer.
5. A parameter can follow a feature. Example: `opacity = 0.4 + 0.6 × bass_att`. The rule has a source feature, a gain, an offset, a range and a smoothing time. The visual thread applies it before the layer renders.
6. A change from the UI or MIDI goes through the command queue (section 3.2). The browser layer gets it in the next frame (section 8).

## 7 Visual packages

### 7.1 Form

A visual package is a folder, or a ZIP file with the extension `.dcvis`. It holds:

```
manifest.json      the manifest (section 7.2)
index.html         the entry page (the manifest can name another file)
...                scripts, styles, images, fonts, shaders
LICENSE            the licence of the package
thumbnail.png      a 320 × 180 picture for the package list
```

### 7.2 Manifest

```json
{
  "format": 1,
  "id": "org.example.neon-tunnel",
  "kind": "visual",
  "name": "Neon tunnel",
  "version": "1.2.0",
  "author": "Example Studio",
  "license": "CC-BY-4.0",
  "entry": "index.html",
  "taps": ["program"],
  "features": ["bands", "spectrum", "beat"],
  "render": { "transparent": true, "max_fps": 60 },
  "params": [
    { "id": "speed", "name": "Speed", "type": "float", "min": 0, "max": 4, "default": 1 },
    { "id": "hue", "name": "Hue", "type": "color", "default": "#ff3fa4" },
    { "id": "flash", "name": "Flash", "type": "trigger" }
  ],
  "network": []
}
```

| Key | Rule |
| --- | --- |
| `format` | The manifest format. This document specifies format 1. |
| `kind` | `visual`, `display` or `theme`. The default is `visual`. Section 16 specifies `display` and `theme`. |
| `id` | A reverse-DNS name. It is unique. A newer `version` of the same `id` replaces the older one. |
| `license` | An SPDX licence identifier. The program shows it in the package list. |
| `taps` | The feature taps that the page uses (section 5.1). The default is `["program"]`. |
| `features` | The feature fields that the page uses. The program sends only these fields. The default is all fields except `waveform` and `spectrum`. |
| `render.transparent` | When true, the page has a transparent background. |
| `network` | The origins that the page can connect to. The default is none (section 12). |

### 7.3 Storage

The program keeps the installed packages in the user data folder (`dc::folders`), in `visuals/<id>/<version>/`. A station can keep packages as assets of kind `graphics` in `dc_assets`, so that each host gets the same packages (see [asset-storage.md](asset-storage.md)).

## 8 JavaScript API

The browser layer adds the object `window.deckcast` to each page of a package before the scripts of the page run.

```js
// Calls the function once for each frame of the output, before the frame renders.
deckcast.onFrame((f) => {
  // f.time, f.dt, f.frame
  // f.rms[0..1], f.peak[0..1], f.loudness
  // f.bass, f.mid, f.treb, f.bassAtt, f.midAtt, f.trebAtt
  // f.bands: Float32Array(8), f.spectrum: Float32Array(256)
  // f.waveform: [Float32Array(1024), Float32Array(1024)]
  // f.beat, f.beatPhase, f.barPhase, f.bpm, f.beatSource, f.onset
  // f.events: [{ type: "lyric_line", text: "...", start: 12.5, end: 15.0 }]
  // f.taps: { "deck:1": { ... }, ... } when the manifest asks for more taps
});

// Calls the function when a parameter changes. It also calls it once for each parameter at the start.
deckcast.onParam((id, value) => { /* ... */ });

// The current now-playing data, or null.
deckcast.nowPlaying;   // { title, artist, album, artworkUrl, durationMs, positionMs }

// The program and the output.
deckcast.host;         // { app: "floor", version: "1.0.0", width: 1920, height: 1080, fps: 60 }

// Tells the program that the page is ready. The layer stays hidden until this call or for 5 s.
deckcast.ready();

// An object like the Web Audio AnalyserNode, for existing web visuals.
const analyser = deckcast.createAnalyser({ tap: "program", fftSize: 2048 });
analyser.getByteFrequencyData(array);
analyser.getFloatTimeDomainData(array);
```

Rules:

1. `onFrame` callbacks run in the `requestAnimationFrame` step of the page. A page that uses `requestAnimationFrame` itself gets the newest features in `deckcast.frame`.
2. The arrays are the same objects in each frame. The page must copy an array if it keeps the values.
3. `createAnalyser()` gives data from the features of the tap, not from Web Audio. It does not need an `AudioContext`. It helps to port web visuals that use an `AnalyserNode`.
4. `artworkUrl` is a `deckcast://artwork/<id>` URL that the browser layer serves from the library. The page cannot read other library data.
5. The program sends only the fields of `features` in the manifest. This keeps the data for each frame small.
6. The API has a version: `deckcast.apiVersion` is 1. A later version only adds members.

A test page in core (`libs/visual/test-pages/`) shows each field. Designers can open it in a normal browser: there, a small script makes fake features, so that a designer can work without DeckCast.

## 9 Browser layer

### 9.1 Engine

The first browser engine is the Chromium Embedded Framework (CEF). Section 12 compares the engines.

1. The module `dc_visual_cef` uses the off-screen rendering of CEF (windowless rendering). CEF renders each page into a buffer, not into a window.
2. All browser layers of one program share one CEF instance. Each layer is one CEF browser with its own render process.
3. CEF runs its helper processes from a helper executable that the program ships beside CEF.
4. The program installs CEF as a separate download (about 100 MB to 200 MB for each platform). Without it, browser layers show "not available".

### 9.2 Frames

1. Phase V2: the browser renders with software compositing or GPU compositing. CEF gives each frame as BGRA pixels in `OnPaint`. The module copies the dirty rectangles into a buffer that the visual thread reads. The GPU compositor uploads the buffer into a texture.
2. Phase V4: the module uses the shared-texture path of CEF (`OnAcceleratedPaint`). The frame stays on the GPU: a D3D11 shared handle on Windows, an IOSurface on macOS and a dma-buf on Linux. The compositor imports the texture without a copy. When the import fails, the module goes back to `OnPaint`.
3. The browser renders at `render_size` and `max_fps` of the layer (section 4.1). CEF calls this the windowless frame rate.
4. When a page does not give a new frame in time, the compositor draws its last frame. It does not wait for the browser.

### 9.3 Features into the page

1. For each frame, the visual thread writes the features that the manifest asks for into one binary message. The size of the message is fixed for the package.
2. The module sends the message to the render process with a CEF shared-memory process message. The render process copies the values into the typed arrays of `window.deckcast` and runs the `onFrame` callbacks.
3. The module does not send a frame message when the last message is not yet used. The page then gets the newest values in its next frame, and no queue grows.

### 9.4 Audio and input

1. The browser does not play audio. The module mutes each browser.
2. The browser gets no keyboard or mouse input from the audience. The UI can open a preview of a layer for a designer, with input and the CEF developer tools.

### 9.5 Faults

1. When a render process stops, the layer shows its last frame and then the fallback color of the layer. The module starts the page again after 2 s, then 4 s, 8 s and at most 60 s.
2. When a page uses more than its frame-time budget for 30 frames, the program shows a warning on the layer. When `max_fps` is `auto`, it halves the frame rate of the layer.
3. A fault in one layer does not stop the other layers or the output.

## 10 MilkDrop

### 10.1 libprojectM

The module `dc_visual_projectm` uses libprojectM 4. libprojectM reads MilkDrop presets (`.milk`) and renders them with OpenGL 3.3 or OpenGL ES 3.

1. The module loads libprojectM as a shared library when the program runs (section 13.4).
2. The visual thread gives the samples of the tap to libprojectM with `projectm_pcm_add_float` once for each frame. libprojectM calculates its own MilkDrop bands from these samples.
3. libprojectM renders into a framebuffer object of the GL context of the visual thread. The compositor uses the texture of the framebuffer. There is no copy.
4. The layer has a playlist of presets. It changes the preset after `preset_duration_s`, on a beat when `beat_source` is not `none`, with a soft cut of `soft_cut_s`.
5. A preset that libprojectM cannot read is skipped. The program writes its name to the log.

### 10.2 MilkDrop in a browser layer

butterchurn is a WebGL 2 implementation of MilkDrop with the MIT licence. A visual package can contain butterchurn and its converted presets. The package feeds butterchurn from `deckcast.createAnalyser()` or from `f.waveform`. This path needs no libprojectM. It works in every build that has the browser module. Core ships one example package of this type.

### 10.3 Presets

1. Core does not ship third-party preset packs. The licence of each preset belongs to its author, and many packs do not state a licence.
2. The user imports a folder of `.milk` files. The program keeps the folder path in the settings and does not copy the files.
3. DeckCast can ship a small set of presets that the project makes, under CC0 or MIT.

## 11 FFGL plugins

### 11.1 Interface

FFGL (FreeFrame GL) is an open plugin interface for real-time video. A plugin is a shared library with one entry function, `plugMain`. The host calls it with a function code (`FF_INSTANTIATE_GL`, `FF_PROCESS_OPENGL`, `FF_SET_PARAMETER` and others) and a pointer to the data of the call. The plugin draws with OpenGL into the framebuffer that the host binds.

The FFGL host of `dc_visual` uses version 2 of the interface (the FFGL 2 SDK of Resolume). It does not load FreeFrame 1 plugins (CPU only) or FFGL 1.x plugins (fixed-function OpenGL).

| Plugin type | FFGL constant | Use in DeckCast |
| --- | --- | --- |
| Source | `FF_SOURCE` | A layer of type `ffgl` (section 4.7) |
| Effect | `FF_EFFECT` | An effect in the effect chain of a layer or of an output (section 11.4) |
| Mixer | `FF_MIXER` | A transition between two scenes. The host gives the old scene and the new scene as two input textures, and moves a parameter from 0 to 1. |

### 11.2 OpenGL context

1. FFGL plugins need an OpenGL core-profile context. Thus FFGL works only with the GPU compositor (section 14.2). The CPU compositor shows FFGL layers as "not available" and skips FFGL effects.
2. When `DC_WITH_FFGL` is ON, the visual thread asks for the highest core-profile context of the driver: OpenGL 4.6 on Windows and Linux when the driver has it, and OpenGL 4.1 on macOS. A plugin that needs more than the context gives fails in `FF_INSTANTIATE_GL`. The host then shows the layer as "not available" and writes the cause to the log.
3. The visual thread has its own context, which shares textures with the `dc_ui` context. A plugin can change the GL state. This must not change the state of the `dc_ui` windows.
4. Before each call, the host binds the framebuffer of the output texture and gives its handle in `HostFBO`. After each call, the host sets the state that the compositor uses again: the framebuffer, the viewport, the program, the bound textures and vertex arrays, blend, depth and scissor.
5. The host calls all plugins on the visual thread only. It never calls a plugin from the audio callback or the UI thread.

### 11.3 Data into the plugin

| FFGL call | Value from DeckCast |
| --- | --- |
| `FF_SET_TIME` | `time_s` of the features (section 5.2), when the plugin has the capability `FF_CAP_SET_TIME` |
| `FF_SET_BEATINFO` | `bpm` and `bar_phase` of the features. When `beat_source` is `none`, `bpm` is 0. |
| `FF_SET_SAMPLERATE` | The sample rate of the feature tap |
| `FF_SET_HOSTINFO` | The program name (`DeckCast Floor`, `DeckCast Vox` or `DeckCast Air`) and its version |
| A buffer parameter with the usage `FF_USAGE_FFT` | The `spectrum` of the features, mapped to the number of elements that the plugin asks for |

The host makes these calls before `FF_PROCESS_OPENGL` in each frame. They use the features of the tap of the layer, with the latency alignment of section 3.3.

### 11.4 Effect chains

1. Each layer has an effect chain (`effects` in section 4.1). Each output has an effect chain too. It changes the full frame after the compositor.
2. An effect entry has the plugin ID, `enabled`, a `mix` value from 0 to 1 and its parameter values. With `mix` less than 1, the compositor blends the input and the output of the effect.
3. The host renders the layer, then each effect in the order of the chain. It uses two textures of the render size of the layer and swaps them after each effect. It allocates the textures when the layer starts or changes size, not in each frame.
4. An effect chain works on each layer type, also on browser and MilkDrop layers.

### 11.5 Parameters

The host reads the parameters of the plugin and shows them as parameters of section 6:

| FFGL type | DeckCast type |
| --- | --- |
| `FF_TYPE_STANDARD` and the ranges of `FF_GET_RANGE` | `float` |
| `FF_TYPE_INTEGER` | `int` |
| `FF_TYPE_BOOLEAN` | `bool` |
| `FF_TYPE_EVENT` | `trigger` |
| `FF_TYPE_OPTION` | `choice` |
| `FF_TYPE_TEXT` | `text` |
| `FF_TYPE_FILE` | `text`, with a file dialog that uses the extensions of the plugin |
| `FF_TYPE_RED`, `FF_TYPE_GREEN`, `FF_TYPE_BLUE`, or `FF_TYPE_HUE`, `FF_TYPE_SATURATION`, `FF_TYPE_BRIGHTNESS` and `FF_TYPE_ALPHA` in sequence | One `color` |
| `FF_TYPE_XPOS`, `FF_TYPE_YPOS` | `float`, shown as one 2D position |
| `FF_TYPE_BUFFER` with `FF_USAGE_FFT` | No control. The host fills it (section 11.3). |

1. The parameter names of the plugin are the keys in a scene. The display names (`FF_GET_PARAM_DISPLAY_NAME`) are the labels in the UI.
2. MIDI learn and the parameter rules of section 6 work on FFGL parameters as on other parameters.
3. When a plugin changes its own parameter values or option lists, the host reads the change and updates the UI.

### 11.6 Plugin folders and scan

1. The program loads plugins from the folder `visuals/ffgl/` in the user data folder, and from folders that the user adds, for example the "Extra Effects" folder of Resolume.
2. The host scans a new or changed plugin in a separate scan process. The scan process loads the plugin, calls `FF_GET_INFO`, `FF_GET_PLUGIN_CAPS` and the parameter functions, and makes one instance in a hidden context. When the scan process stops or does not answer in 10 s, the host marks the plugin as "failed" and does not load it in the program.
3. The host keeps the scan results (name, type, parameters, thumbnail from `FF_GET_THUMBNAIL`, file size and time) in a cache, and scans a plugin again only when its file changes.
4. The program loads only plugins for its own CPU. A 64-bit program loads only 64-bit plugins. On Apple silicon, a plugin must be built for arm64 or as a universal binary.
5. Most published FFGL plugins are for Windows and macOS. The Linux host works, but few Linux plugins exist.

### 11.7 Faults and budgets

1. A plugin runs in the process of the program. A crash in a plugin stops the program. The scan process (section 11.6) finds most bad plugins before they go on screen. The program also writes the plugin in use to a crash marker file before each call, so that it can disable that plugin after a crash and tell the user.
2. The host measures the GPU time of each plugin with OpenGL timer queries (`GL_TIME_ELAPSED`), and its CPU time. It reads the timer results one frame late, so that it does not wait for the GPU.
3. The default budget of one plugin is 2 ms of GPU time at 1920 × 1080. When a plugin uses more than its budget for 30 frames, the program shows a warning on the layer. When `max_fps` of the layer is `auto`, it halves the frame rate of the layer.
4. A later phase can move plugins into a separate plugin process that shares textures with the program (D3D11 shared handles, IOSurface or dma-buf), so that a crash does not stop the output. Section 18 lists this as an open question.

## 12 Security

A web page is code from outside the program. The browser layer limits it:

1. Pages load only from their package, through the `deckcast://package/<id>/` scheme. `file://` URLs are blocked.
2. The page can connect only to the origins in `network` of its manifest. The program shows these origins before it installs the package. The setting "Allow remote pages" is OFF by default. When it is ON, a layer can show a URL in place of a package.
3. The CEF sandbox is ON on each platform where CEF supports it.
4. Pop-up windows, downloads, plug-ins, notifications, the camera, the microphone, geolocation and the clipboard are blocked.
5. The `deckcast` object gives only the data of section 8. It gives no file, library or settings access.
6. The browser layer uses a separate browser profile with no stored passwords. It deletes its cache when the program stops, except the cache of the package files.

## 13 Engines and licences

### 13.1 Browser engines

| Engine | Licence | Off-screen frames | Platforms | GPL build | Commercial build | Decision |
| --- | --- | --- | --- | --- | --- | --- |
| CEF (Chromium) | BSD-3-Clause. Chromium contains many third-party parts, mostly BSD, MIT and Apache-2.0, and some LGPL. | Yes: `OnPaint` (CPU) and `OnAcceleratedPaint` (shared texture). OBS Studio uses this for its browser source. | Windows, macOS, Linux (x64 and ARM64). No 32-bit Linux build. | Yes | Yes. Keep the licence file of CEF and the Chromium credits with the program. | First engine |
| WPE WebKit | BSD-2-Clause and LGPL-2.1 (WebCore and JavaScriptCore parts) | Yes, through WPEPlatform (headless and its own buffer types) | Linux | Yes | Yes, as a shared library | Candidate for a Linux-only or ARM build later |
| Servo | MPL-2.0 | Yes: the embedding API reads back pixels; it has WebGL and WebGPU | Windows, macOS, Linux | Yes (MPL-2.0 permits GPL combination) | Yes | Watch. The API changes each month and web compatibility is not yet complete. |
| Qt WebEngine | LGPL-3 or GPL, or a Qt commercial licence | Yes | All | Yes | Needs Qt | No: core does not use Qt |
| System web views (WebView2, WKWebView, WebKitGTK) | Different for each platform. The WebView2 runtime is not open source. | No portable way to get frames with alpha at the frame rate | Different for each platform | - | - | No |
| Ultralight | Proprietary | Yes | All | No | Only with a paid licence | No |

CEF builds do not decode H.264 and AAC by default, because of patent licences. DeckCast uses the default CEF builds. A visual package must use free formats for video and audio: WebM (VP8, VP9, AV1), Ogg, Opus and PNG or WebP images.

### 13.2 MilkDrop implementations

| Implementation | Licence | GPL build | Commercial build | Decision |
| --- | --- | --- | --- | --- |
| libprojectM 4 | LGPL-2.1-or-later | Yes | Yes, as a shared library that the user can replace. Keep its licence and notice with the program. | Native MilkDrop layer |
| butterchurn | MIT | Yes | Yes. Keep its copyright notice in the package. | Example package in a browser layer |
| MilkDrop 2 (original) | BSD-3-Clause (2.25c) | - | - | No: it needs Windows and DirectX 9 |
| Presets | The licence of each author. Often not stated. | Not shipped | Not shipped | The user imports them (section 10.3) |

### 13.3 FFGL

| Part | Licence | GPL build | Commercial build | Decision |
| --- | --- | --- | --- | --- |
| FFGL SDK (headers and helper library of Resolume) | BSD-3-Clause | Yes | Yes. Keep the copyright notice and licence text with the program. | The host uses only `FFGL.h`. The host can declare the part of the interface that it uses, as `dc_ndi` declares the NDI API, with the BSD notice in the file. |
| FFGL plugins of other authors | The licence of each author. Many are proprietary. | See the notes below | Yes | The user installs them. Core does not ship them. |
| The example plugins of the SDK | BSD-3-Clause | Yes | Yes | The tests build some of them as test plugins. |

Notes:

1. The commercial build can load proprietary plugins with no condition.
2. A GPL program that loads a non-free plugin into its process can make one combined work. Some lawyers think that the GPL then does not permit the distribution of the combination. The FSF recommends a licence exception in this case. Before a release of the GPL build with FFGL, the copyright holder adds a GPL exception that permits the GPL build to load FFGL plugins with any licence. This is the same type of exception as the NDI exception of [licensing.md](../licensing.md).
3. "FreeFrame" and "Resolume" are names of other projects and companies. The product can say "supports FFGL plugins". It must not use their logos without permission.

### 13.4 Build rules

1. The CMake option `DC_WITH_CEF` builds `dc_visual_cef`. The option `DC_WITH_PROJECTM` builds `dc_visual_projectm`. The option `DC_WITH_FFGL` builds the FFGL host. All three are OFF by default. The presets set them ON for the platforms in the tables.
2. The three options are permitted in the GPL build and in the commercial build. They are not GPL-only options.
3. The modules link CEF and libprojectM as shared libraries. libprojectM comes from vcpkg with a dynamic triplet, or from the operating system. This follows the LGPL rule of [licensing.md](../licensing.md).
4. CEF and libprojectM are BSD-3-Clause and LGPL-2.1-or-later. Both are compatible with GPL-3.0-or-later, so the GPL build needs no licence exception for them. This is different from the NDI runtime.
5. The About box lists CEF, the Chromium credits, libprojectM and the packages that the user installed, with their licences. See [about.md](../about.md).
6. When the implementation starts, add CEF, libprojectM and FFGL to [licensing.md](../licensing.md).

## 14 Outputs and performance

### 14.1 Output targets

| Target | Use | Notes |
| --- | --- | --- |
| Window | A projector or a club screen | A full-screen window of `dc_ui` on a display that the user selects. It does not show the control UI. |
| NDI | Resolume, vMix, OBS, a second computer | `dc::ndi::ProgramOutput::send_picture()`, with alpha when the bottom layer is transparent. The GPU compositor reads back the frame with a pixel buffer object, one frame late, so that the visual thread does not wait. |
| OBS | Streams and recordings | NDI into OBS through the DistroAV plugin. `dc_obs` can change the OBS scene when the DeckCast scene changes. A designer can also load a visual package in an OBS browser source, because the test page script (section 8) can take features from a WebSocket that the program opens. |
| Memory | Tests and benchmarks | A `SoftwareSurface` with no window. |

One stack can go to more than one target. A program can have more than one stack, for example one for the main screen and one for the DJ booth.

### 14.2 Compositors

1. The CPU compositor draws with ThorVG into a `SoftwareSurface`. It works on every computer. It cannot show MilkDrop layers or FFGL plugins, because libprojectM and FFGL need OpenGL.
2. The GPU compositor draws with OpenGL 3.3 or higher in the context of the visual thread. It shares textures with the `dc_ui` GL context. With FFGL, the context is the highest core profile of the driver (section 11.2). On macOS it uses OpenGL 4.1 until the WebGPU (Metal) part of `dc_ui` exists. When `dc_ui` moves to WebGPU, FFGL and libprojectM stay on an OpenGL context of the visual thread, and the compositor imports their textures.
3. The visual thread selects the compositor with the rules of the `dc_ui` renderer: the GPU when the driver renders with hardware, the CPU in other cases.

### 14.3 Budgets

The reference computer is the computer of the `dc_ui` benchmarks. At 1920 × 1080 and 60 frames per second:

| Work | Budget for each frame |
| --- | --- |
| Audio features, one tap | 0.1 ms |
| Feature message to one browser layer | 0.05 ms |
| GPU compositor, 6 layers | 1 ms on the visual thread |
| CPU compositor, 4 layers, no MilkDrop | 8 ms |
| NDI read-back and send | 2 ms on the visual thread |
| FFGL host overhead for one plugin (calls, parameter and FFT updates, state reset), without the work of the plugin | 0.05 ms on the visual thread |
| One FFGL plugin, its own work | 2 ms of GPU time (default budget, section 11.7) |

The audio callback adds only the ring-buffer write. It must stay below 1 µs for a block of 256 frames.

### 14.4 Benchmarks

`libs/visual/bench/` has these Google Benchmark benchmarks. CI runs them on each pull request and compares them with main (see [benchmarks.md](../benchmarks.md)).

| Benchmark | Measures |
| --- | --- |
| `BM_TapWrite/256` | The ring-buffer write in the audio callback, for a block of 256 stereo frames |
| `BM_Features/<fps>` | One `Features` record from 2048 samples, at 30, 60 and 120 frames per second |
| `BM_SpectrumMap` | The map from 1025 FFT bins to 256 spectrum bins and 8 bands |
| `BM_BeatDetect` | The onset value and the beat detector for one frame |
| `BM_GridBeat` | The beat phase from a beat grid and a play position |
| `BM_FeatureMessage/<fields>` | The binary message for a browser layer, with all fields and with the default fields |
| `BM_CompositeCpu/<layers>` | The CPU compositor at 1920 × 1080 with 2, 4 and 8 layers |
| `BM_CompositeGpu/<layers>` | The GPU compositor with 2, 6 and 12 layers (skipped with no GPU) |
| `BM_BrowserUpload` | The copy of a 1920 × 1080 `OnPaint` buffer into a texture, full and with dirty rectangles |
| `BM_ProjectmFrame` | One libprojectM frame of a fixed test preset at 1920 × 1080 (skipped when the module is not installed) |
| `BM_FfglCall` | The host overhead of one `FF_PROCESS_OPENGL` call with a test plugin that does no work: time, beat, parameters and the GL state reset |
| `BM_FfglFftFill/<elements>` | The map of the 256-bin spectrum to an FFT buffer parameter of 64, 512 and 1024 elements |
| `BM_FfglChain/<effects>` | An effect chain of 1, 4 and 8 SDK example effects at 1920 × 1080 (skipped with no GPU) |
| `BM_ParamRules/<rules>` | The parameter rules of section 6 for 10 and 100 rules |

Each benchmark gives the throughput with `SetItemsProcessed` (frames). The `BM_TapWrite` benchmark runs under `dc::testing::AllocGuard` in its test twin, to prove that it does not allocate.

## 15 Phases

| Phase | Contents |
| --- | --- |
| V1 | `dc_visual` with the layer model, scenes, the command queue, the feature tap, the audio features with benchmarks, the CPU compositor, the color, image and `ui` layers, and the window and NDI outputs |
| V2 | `dc_visual_cef`: browser layers with `OnPaint`, visual packages, the `window.deckcast` API, the test page, security rules and faults |
| V3 | `dc_visual_projectm`: MilkDrop layers and playlists. The butterchurn example package |
| V4 | The GPU compositor, the shared textures of CEF, the PBO read-back for NDI, transitions between scenes |
| V5 | The FFGL host: source layers, effect chains on layers and outputs, mixers as transitions, the scan process, timer queries and budgets |
| V6 | Parameters that follow features, MIDI learn of parameters, `dc_obs` scene links, the NDI input layer |
| V7 | The programs: the visuals panel and output settings in Floor, Vox and Air (section 16). The Vox display packages, the display data API, themes and the default theme (section 17) |

## 16 Use in the programs

| Program | Default stack | Special parts |
| --- | --- | --- |
| Floor | A MilkDrop or browser background, a logo image, an optional now-playing `ui` layer | FFGL effects on the background, mapped to MIDI. Taps for each deck. The beat comes from the beat grid. The crossfader and the deck events go to the pages. MIDI controls the opacity of layers. |
| Vox | A browser or MilkDrop background, the lyrics display, the singer rotation display | The crowd displays are browser layers with `display` packages (section 17). The lyrics display is always on top. `lyric_line` and `singer_up` events go to the background pages too, so that a background can react to the song. CD+G pictures become a layer when Vox can decode them. |
| Air | A browser background, a now-playing lower third (browser layer), a station logo | The output goes to NDI and OBS for video radio. The `segue`, `jingle` and `mic_open` events go to the pages. The graphics packages can be assets of the station (section 7.3). |

## 17 Crowd displays and themes

### 17.1 Rules

1. Vox builds each crowd display as a browser layer with a `display` package. Vox has no crowd display that is only in C++.
2. Vox ships a default package for each display (section 17.2). An install can replace a default package with a different package of the same display type, or change its look with a theme (section 17.4).
3. When the browser module is not installed, Vox shows simple `ui` layers for the lyrics and the rotation, and a warning in the output settings. These fallback layers do not use themes.

### 17.2 Display types

| Display type | Data | Default package |
| --- | --- | --- |
| `vox.lyrics` | The lyric lines and the timing of each word, the song position, the singer, the key change, the countdown to the first line | `org.deckcast.vox.lyrics` |
| `vox.rotation` | The current singer, the next singers (names only), the wait time for each | `org.deckcast.vox.rotation` |
| `vox.between` | The screen between two singers: the next singer, the song title, the request QR code, messages of the host | `org.deckcast.vox.between` |
| `vox.requests` | The request URL, its QR code and the request rules of the venue | `org.deckcast.vox.requests` |
| `vox.message` | A full-screen message of the host, for example "Last call" | `org.deckcast.vox.message` |
| `now_playing` | The now-playing data of Floor and Air (section 5.5) | `org.deckcast.now-playing` |

A `display` package names its display type in the manifest key `display`. One package can show more than one type: then `display` is a list, and the page reads `deckcast.display.type`.

### 17.3 Display data API

A `display` package gets the data of its type through `deckcast.display`, in addition to the API of section 8:

```js
deckcast.display.type;                 // "vox.lyrics"
deckcast.display.data;                 // the current data of the type
deckcast.display.onChange((data) => { /* the data changed */ });
deckcast.display.position();           // the song position in seconds, for the current frame
```

1. The data of each type is a JSON object. Its schema is in `libs/visual/schemas/<type>.json`. A schema has a version. A later version only adds fields.
2. Lyric timing must be exact. The page gets the timing of each line and word in song seconds, and reads `position()` in each frame. It does not count time itself. `position()` includes the latency alignment of section 3.3.
3. The rotation data has only the display names that the singers gave. It has no other personal data.
4. The QR code comes as an SVG data URL from Vox, so that the page needs no QR library.

### 17.4 Themes

A `theme` package changes the look of all `display` packages of an install. It has no HTML page:

```
manifest.json      "kind": "theme"
theme.css          values for the custom properties of section 17.5
fonts/             fonts with their licence files
images/            logo, backgrounds
LICENSE
```

1. The user selects one theme for each program, or for each output (for example a different theme for the bar screen).
2. The browser layer adds `theme.css` to each `display` page after the CSS of the page. The page gets the theme files through `deckcast://theme/`.
3. `deckcast.theme` gives the values as an object, and `deckcast.theme.onChange()` tells the page that the user selected a different theme. The page does not load again.
4. A theme can also set the background layers of a scene: a visual package, a MilkDrop preset or an image. The user can keep or replace these layers.
5. Vox ships a default theme that matches the DeckCast brand, in light and dark forms.

### 17.5 Theme properties

Each `display` package must use these CSS custom properties for its look, so that each theme works with each display package:

| Property | Use |
| --- | --- |
| `--dc-bg`, `--dc-surface`, `--dc-text`, `--dc-text-muted` | Background, panels and text |
| `--dc-accent`, `--dc-accent-text` | The highlight color and the text on it |
| `--dc-sung`, `--dc-unsung` | The lyric word colors before and after the wipe |
| `--dc-font-display`, `--dc-font-body` | The font families |
| `--dc-radius`, `--dc-gap` | Corner radius and spacing |
| `--dc-logo` | The URL of the logo |
| `--dc-safe-area` | The margin from the edge of the screen, for projectors and TVs with overscan |

A package can define more properties with its own prefix. A theme that does not set a property gets the value of the default theme.

### 17.6 Install and update

1. The user installs a `.dcvis` file from the visuals panel, or the station server deploys it as an asset (section 7.3).
2. The program checks the manifest, the `kind`, the `display` types and the `network` origins before it installs the package. It shows the licence.
3. The program keeps each installed version. The user can go back to an older version.
4. The default packages and the default theme are in the program and cannot be removed. A user package with the same `id` cannot replace them. The user selects a different package in place of them.

## 18 Open questions

1. Must `dc_visual` render the `dc_ui` control window and the visual output in one GL context, or in two contexts that share textures? Two contexts are safer. One context is faster.
2. Does Vox need a separate CD+G layer type, or can the lyrics display package draw CD+G pictures that Vox decodes?
3. Must the program let a visual package read the artwork pixels, for example to take colors from the cover? This needs a cross-origin rule for `deckcast://artwork/`.
4. When Servo has a stable embedding API, must core add a second browser module for a smaller download?
5. Must FFGL plugins run in a separate plugin process from the start, so that a plugin crash does not stop the output? This costs a texture share across processes on each platform.
6. Must the host also load ISF shaders (Interactive Shader Format, JSON and GLSL), which many VJ programs share? An ISF layer needs no binary plugin, so it has no crash risk.

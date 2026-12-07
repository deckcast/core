# dc_media

`dc_media` is layer 2 of core. It decodes and encodes audio files with FFmpeg. It uses `dc_base` and `dc_formats`. FFmpeg is a private dependency: the public headers do not include FFmpeg headers.

Build it with `DC_WITH_FFMPEG=ON` (the default). It needs FFmpeg 6.0 or later. CI builds it with FFmpeg 9 from vcpkg and FFmpeg 6.1 from Ubuntu (32-bit job).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/media/decoder.hpp` | `Decoder`, `DecoderOptions`, `MediaInfo` and `decode_file` |
| `deckcast/media/encoder.hpp` | `Encoder`, `EncoderOptions`, `Codec`, `encode_file`, `has_encoder` and `ffmpeg_version` |

These classes are not for the audio thread, because they allocate and do file I/O. Use them on a loader thread. Send the samples to the audio thread through a `dc::RingBuffer`.

## Decode

`Decoder::open` opens the best audio stream of a file. FFmpeg reads the format, so any format that FFmpeg reads is accepted. Other streams, for example cover art, are discarded.

- `info()` gives the container, the codec, the sample rate, the channel count, the duration, the bit rate and the tags.
- `read()` gives interleaved `float` samples in whole frames. It gives 0 frames at the end of the file.
- `DecoderOptions` sets the output sample rate and channel count. When they are different from the file, FFmpeg resamples, up-mixes or down-mixes.
- `seek()` moves to an output frame. For formats with exact timestamps (WAV, AIFF, FLAC), the next `read()` starts exactly at that frame. The decoder decodes from the previous seek point and drops the samples before the target. For lossy formats, the position can be some frames off.
- `decode_file()` decodes a whole file into a `formats::PcmAudio`.

A damaged packet is skipped, as players do. A file that is not audio gives an error.

## Encode

`Encoder::create` makes an encoder for one file. `write()` takes interleaved `float` samples. `finish()` writes the end of the file.

The encoder writes to a temporary file (the name with `.tmp` added). `finish()` renames it. When the encoder is destroyed before `finish()`, it removes the temporary file. Thus a failure does not leave a part-written file.

| `Codec` | Encoder | Container | Notes |
| --- | --- | --- | --- |
| `flac` | FFmpeg FLAC | `.flac` | Lossless. `bits_per_sample` 16 or 24 |
| `alac` | FFmpeg ALAC | `.m4a` | Lossless |
| `mp3` | LAME | `.mp3` | With a LAME header, so players can play it gapless |
| `aac` | FFmpeg AAC | `.m4a` | AAC-LC |
| `opus` | libopus | `.opus` | The sample rate becomes 48 kHz |
| `vorbis` | libvorbis | `.ogg` | |

`has_encoder()` tells if the FFmpeg build has the encoder. The FFmpeg FLAC, ALAC and AAC encoders are in every build. The vcpkg build also has LAME, libopus and libvorbis.

`EncoderOptions` also sets the bit rate (lossy codecs), the compression level and the tags.

When the encoder does not accept the input sample rate, the encoder resamples to the nearest higher rate that it accepts.

## Licence

FFmpeg is LGPL. Read [licensing.md](../licensing.md) before you change the FFmpeg features in `vcpkg.json`.

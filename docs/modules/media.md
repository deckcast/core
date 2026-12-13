# dc_media

`dc_media` is layer 2 of core. It decodes and encodes audio files with FFmpeg. It uses `dc_base` and `dc_formats`. FFmpeg is a private dependency: the public headers do not include FFmpeg headers.

Build it with `DC_WITH_FFMPEG=ON` (the default). It needs FFmpeg 6.0 or later. CI builds it with FFmpeg 9 from vcpkg and FFmpeg 6.1 from Ubuntu (32-bit job).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/media/decoder.hpp` | `Decoder` (`open`, `open_memory`), `DecoderOptions`, `MediaInfo` and `decode_file` |
| `deckcast/media/encoder.hpp` | `Encoder`, `EncoderOptions`, `Codec`, `encode_file`, `has_encoder` and `ffmpeg_version` |
| `deckcast/media/encode_queue.hpp` | `EncodeQueue`, `EncodeJob`, `run_encode_job` and `expand_output_template` |

These classes are not for the audio thread, because they allocate and do file I/O. Use them on a loader thread. Send the samples to the audio thread through a `dc::RingBuffer`.

## Decode

`Decoder::open` opens the best audio stream of a file. FFmpeg reads the format, so any format that FFmpeg reads is accepted. Other streams, for example cover art, are discarded.

- `info()` gives the container, the codec, the sample rate, the channel count, the duration, the bit rate and the tags.
- `read()` gives interleaved `float` samples in whole frames. It gives 0 frames at the end of the file.
- `DecoderOptions` sets the output sample rate and channel count. When they are different from the file, FFmpeg resamples, up-mixes or down-mixes.
- `seek()` moves to an output frame. For formats with exact timestamps (WAV, AIFF, FLAC), the next `read()` starts exactly at that frame. The decoder decodes from the previous seek point and drops the samples before the target. For lossy formats, the position can be some frames off.
- `decode_file()` decodes a whole file into a `formats::PcmAudio`.

A damaged packet is skipped, as players do. A file that is not audio gives an error.

`Decoder::open_memory(bytes, name)` decodes the bytes of a file in memory (`dc::SharedBytes`, from `dc::read_file_bytes()`). The decoder keeps the bytes and does no file I/O, so it continues to work when the drive of the file is removed. The name helps FFmpeg to find the format. All other functions are the same as for a file. See [specs/removable-drives.md](../specs/removable-drives.md).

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

## Encode queue

`EncodeQueue` encodes files on worker threads, for example the tracks of a CD rip, or a batch of files to convert. It uses `dc::ThreadPool` from `dc_base`.

### Jobs

An `EncodeJob` has these fields:

- `input`: the audio. It is a `std::shared_ptr<const formats::PcmAudio>` (audio in memory) or a path (a file to decode). Many jobs can share one `PcmAudio`. For example, encode one rip to FLAC and to MP3 with one copy in memory.
- `output`: the file to write. The job makes the folders that do not exist.
- `options`: the `EncoderOptions`. The job sets the sample rate and the channel count from the input.
- `overwrite`: when false (the default), the job fails with `conflict` if the output file exists.

The job encodes in blocks of 4096 frames. Between two blocks it reports progress and checks for a cancel. A failed or cancelled job leaves no output file, because the `Encoder` removes its temporary file.

`run_encode_job()` runs one job on the thread that calls it. Its progress function gives a value from 0 to 1. Return false to cancel. Then the job fails with `conflict`.

### The queue

1. Make the queue with a thread count (0 uses the number of hardware threads) and an optional callback.
2. `submit()` adds a job and gives its `JobId`. The jobs start in the order they arrive.
3. `status()` and `statuses()` give a `JobStatus`: the state, the progress, the output path and the error.
4. `cancel()` stops a queued job at once, and a running job at its next block. `cancel_all()` does this for all jobs.
5. `wait()` and `wait_all()` wait until jobs are finished.
6. `clear_finished()` forgets the finished jobs. The queue keeps a status for each job until you call it.

A job goes from `queued` to `running`, and then to `done`, `failed` or `cancelled`. A queued job can go directly to `cancelled`.

The callback receives each state change, and progress in steps of 1 %. It runs on a worker thread, or on the thread that cancels. It must not call the queue. `wait()` and `wait_all()` return only after the callback for the last state returned. Thus a caller that waits sees all the callbacks.

The destructor cancels all jobs and waits until the running jobs stop.

### Output paths

`expand_output_template()` makes an output path from a pattern and the tags of a track, and adds the file extension of the codec.

| Pattern part | Result |
| --- | --- |
| `/` | A new folder |
| `{key}` | The value of the tag. The key is compared without case. A missing tag gives `Unknown` |
| `{key:N}` | The first number in the value, with N digits. `{tracknumber:2}` gives `03` for `3/12` |
| `{{` and `}}` | `{` and `}` |

Example: `{albumartist}/{album}/{tracknumber:2} {title}` with Codec `flac` gives `Artist/Album/03 Title.flac`.

The function makes names that Windows, macOS and Linux accept:

- The characters `< > : " / \ | ? *` and control characters become `_`. Thus a tag value cannot make a folder.
- Spaces at the start, and dots and spaces at the end, are removed. An empty name becomes `_`. Thus `..` becomes `_`.
- A Windows device name (`CON`, `PRN`, `AUX`, `NUL`, `COM1` to `COM9`, `LPT1` to `LPT9`) gets `_` in front.
- A name longer than 200 bytes is cut at a UTF-8 character boundary.

A brace that is not closed, or a width that is not a number, gives a `parse` error.

### Benchmark

`dc_media_bench` has `BM_EncodeQueueFlac`. It encodes eight 10-second tracks to FLAC with 1 and with 4 threads.

## Licence

FFmpeg is LGPL. Read [licensing.md](../licensing.md) before you change the FFmpeg features in `vcpkg.json`.

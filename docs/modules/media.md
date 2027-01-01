# dc_media

`dc_media` is layer 2 of core. It decodes and encodes audio files with FFmpeg, and encodes DVD-Video titles. It uses `dc_base` and `dc_formats`. FFmpeg is a private dependency: the public headers do not include FFmpeg headers.

Build it with `DC_WITH_FFMPEG=ON` (the default). It needs FFmpeg 6.0 or later. CI builds it with FFmpeg 9 from vcpkg and FFmpeg 6.1 from Ubuntu (32-bit job).

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/media/decoder.hpp` | `Decoder` (`open`, `open_memory`), `DecoderOptions`, `MediaInfo`, `channel_bit` and `decode_file` |
| `deckcast/media/encoder.hpp` | `Encoder`, `EncoderOptions`, `Codec`, `encode_file`, `has_encoder` and `ffmpeg_version` |
| `deckcast/media/encode_queue.hpp` | `EncodeQueue`, `EncodeJob`, `run_encode_job` and `expand_output_template` |
| `deckcast/media/dvd_video.hpp` | `TvSystem`, `VideoDisc`, `DvdVideoFormat`, `disc_video_format`, `disc_frame_size`, `disc_audio_rate`, `encode_disc_still`, `RgbFrame`, `FrameArea`, `fit_picture`, `DvdStreamWriter`, `DvdClip`, `DvdTitleSource`, `DvdEncodeReport`, `encode_dvd_title`, `RgbaFrame`, `overlay_from_mattes`, `lay_over`, `DvdMenuVideo`, `DvdMenuSource`, `encode_dvd_menu`, `VideoFrameRequest`, `read_video_frames`, `VideoInfo`, `probe_video` and `read_picture` |
| `deckcast/media/video_reader.hpp` | `VideoReader`, `VideoReaderOptions`, `VideoStreamInfo`, `VideoFrame`, `VideoPlanes`, `VideoScaler` and `RgbaTarget` |
| `deckcast/media/video_writer.hpp` | `VideoWriter`, `VideoWriterOptions`, `VideoFileKind` and `VideoSoundTrack` |
| `deckcast/media/video_picture.hpp` | `VideoPicture`: a 4:2:2 picture with 10 bits |

These classes are not for the audio thread, because they allocate and do file I/O. Use them on a loader thread. Send the samples to the audio thread through a `dc::RingBuffer`.

## Decode

`Decoder::open` opens the best audio stream of a file. FFmpeg reads the format, so any format that FFmpeg reads is accepted. Other streams, for example cover art, are discarded.

- `info()` gives the container, the codec, the sample rate, the channel count, the duration, the bit rate and the tags.
- `read()` gives interleaved `float` samples in whole frames. It gives 0 frames at the end of the file.
- `DecoderOptions` sets the output sample rate and channel count. When they are different from the file, FFmpeg resamples, up-mixes or down-mixes. `DecoderOptions::channel_mask` sets the output speakers (`channel_bit` flags, the values of the FFmpeg channel layout API). The channels then come in the order of the bits, and FFmpeg maps the speakers of the file to them. `MediaInfo::channel_mask` gives the speakers of the file, or 0 when the file does not name them. The DVD-Audio surround disc of Dub uses it to put each speaker in its channel group.
- `seek()` moves to an output frame. For formats with exact timestamps (WAV, AIFF, FLAC), the next `read()` starts exactly at that frame. The decoder decodes from the previous seek point and drops the samples before the target. For lossy formats, the position can be some frames off.
- `decode_file()` decodes a whole file into a `formats::PcmAudio`.

A damaged packet is skipped, as players do. A file that is not audio gives an error.

`DecoderOptions::threads` sets the number of threads for FLAC. Each FLAC frame is independent, so some threads decode groups of 32 packets, each with its own FFmpeg decoder. The samples are the same as with one thread. The other codecs use one thread. More threads help only a caller that reads long parts, for example the raw capture of a LaserDisc: 4 million samples take 55 ms with one thread and 22 ms with four.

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

## Video for playback

`VideoReader` decodes the best video stream of an input, one frame at a time, in the order of display.

- `open()` opens a file. `open_url()` opens a stream that FFmpeg reads, for example MPEG-TS over UDP or RTP multicast (`udp://239.1.1.1:5000`), and HLS (`http://server/live.m3u8`). SRT needs an FFmpeg build with libsrt, which the vcpkg build does not have.
- `read()` gives a `VideoFrame`. An empty frame is the end of the input. Damaged data is skipped.
- `seek()` moves to a time. The next `read()` gives the frame that shows at that time, not the key frame before it.
- `VideoReaderOptions::live` opens a stream fast: FFmpeg examines 1 s of it at most. `looping` starts again at the end, and the frame times continue to go up. `timeout` limits each wait for data. `cancel` stops a call that waits.

- `VideoReaderOptions::hardware` uses the video decoder of a Linux board through V4L2 (the `*_v4l2m2m` decoders of FFmpeg), for example on a Raspberry Pi. When the board has no decoder for the input, the reader uses the processor. `VideoStreamInfo::decoder` names the decoder in use. The reader copies each frame to normal memory, because the hardware stops when too many of its buffers are in use.

The time of a frame is in seconds from the start of the input. A copy of a `VideoFrame` shares its pixels, so a decode thread can put frames in a queue for the thread that draws them.

`VideoScaler` converts a frame to RGBA pixels of any size with `libswscale`. It uses the colour matrix and the range that the frame names. A frame that names no matrix gets BT.709 at a height of 720 or more, and BT.601 below. Use one scaler for each video on the screen, because a scaler keeps its tables for the last shape.

`VideoFrame::planes()` gives the Y, U and V pixels of an 8-bit 4:2:0 frame, with its colour matrix and range. Display hardware can show them with no conversion and no scale by the processor.

`BM_VideoRead` and `BM_VideoScale` in `dc_media_bench` measure both.

## Video files for archives and editors

`VideoWriter` writes interlaced 4:2:2 pictures with 10 bits and any number of PCM sound tracks. `VideoFileKind::ffv1` makes a lossless Matroska file. `VideoFileKind::prores` makes a QuickTime file with ProRes 422 HQ.

1. `create()` makes the file from the settings.
2. For each picture, call `write_picture()`, then `write_sound()` for each track. Then the parts of the file are in a good order.
3. `finish()` completes the file. Without it, the file is damaged.

The file names the field order, the shape of the pixels and the colour matrix. `BM_VideoWrite` measures both kinds: 4.0 ms for an FFV1 picture and 11 ms for a ProRes picture on 4 processor cores.

`Codec::wav` of `Encoder` writes PCM with 16 or 24 bits. A file that is larger than 4 GB becomes an RF64 file.

## DVD-Video encode

`DvdStreamWriter` writes the MPEG-2 program stream that DVD-Video authoring cuts into VOB files. FFmpeg does the work: the `mpeg2video` and `ac3` encoders, the `dvd` muxer and `libswscale` for the colour conversion and the scale.

| Setting | NTSC | PAL |
| --- | --- | --- |
| Frame | 720×480 | 720×576 |
| Frame rate | 30000/1001 | 25 |
| GOP | 18 frames, 2 B-frames | 15 frames, 2 B-frames |
| Pixel shape 4:3 / 16:9 | 8:9 / 32:27 | 16:15 / 64:45 |

The video rate is 6000 kbit/s by default (1000 to 9000), the peak rate is at most 9000 kbit/s, and the buffer is 224 KiB. The audio is AC-3 at 48 kHz in stereo, 192 kbit/s by default (96 to 448). Video and audio together are at most 9800 kbit/s. The muxer writes 2048-byte packs at a multiplex rate of 10.08 Mbit/s. `finish()` pads the audio with silence to the length of the video.

`write_frame()` takes RGB pictures. A picture of the frame size goes in as it is. A picture of another size goes into the frame with `fit_picture()`: the largest area with the shape of the picture on the TV, with black bars. The sizes are even.

`encode_dvd_title()` makes one title from `DvdClip`s:

- **Video:** the best video stream from `in` to `out` (0: the end). The frames are fitted into the frame with their pixel shape. The newest decoded frame at each DVD frame time is used, so frames repeat or drop for the frame rate. The sound comes from the audio `Decoder` at 48 kHz, from the same `in` time.
- **Picture:** `read_picture()` reads it, and it shows for its `duration` (0: the slide time of the title). When the next clip is a picture too, the last frames mix into it over the crossfade time.
- **Music:** when the title has music, it plays in place of the clip sound, then silence.

The report gives the frames, the length and the start of each clip (for the chapters). A set cancel flag stops the encode with a `conflict` error. `probe_video()` gives the facts of a video file. All times are 90 kHz ticks, as in `dc_dvd`.

`encode_dvd_menu()` makes the video of one menu page for its length (Dub milestone 7, step 9):

- **Still:** the picture of the page, fitted into the frame, for each frame.
- **Moving:** the frames of the background video, and the page over each frame (`lay_over()`). At the end of the video, the video starts again from its start.
- **Videos in parts:** each `DvdMenuVideo` (for example the video of a scene button) plays in its rectangle from its start time, over the background and under the page. At the end of the file it starts again from its start time.
- **Sound:** the music plays once from its start, then silence. A menu without music has silence.

`read_video_frames()` reads a video for the menu editor of Dub: 12 frames in a second from a start time, each one scaled to cover 320 × 240 with the middle kept, and at most 720 frames (60 s). A program stream seeks by bytes and can land after the start time, so the read seeks earlier again (1 s, then 10 s, then the start of the file) until the first frame is not after the start time.

The page over a video is an `RgbaFrame` with see-through parts. `overlay_from_mattes()` makes it from two paints of the page: one on black and one on white. A pixel that is the same in both paints covers the video. A pixel that is black on black and white on white lets the video through. Between the two, alpha = 255 − (white − black), and the colour is the black paint divided by alpha. A painter that draws with alpha blending gives the exact see-through parts in this way. `lay_over()` scales the overlay to the frame with the nearest pixel and mixes each pixel by its alpha.

`BM_DvdWriteFrames` encodes 30 frames (1 s of NTSC) of a full-size picture. `BM_LayOverlay` lays a 640 × 480 page over a 720 × 480 frame (each frame of a moving menu). `BM_ReadVideoFrames` reads 2 s of a stream as frames for the editor.

## Video CD and Super Video CD encode

`DvdVideoFormat::disc` selects the disc. The same writer and the same `encode_dvd_title()` and `encode_dvd_menu()` make the streams of the three discs. `disc_video_format(disc, system)` gives the usual rates. A table (`DiscProfile` in `dvd_video.cpp`) holds what each disc asks for.

| Setting | DVD | Video CD | Super Video CD |
| --- | --- | --- | --- |
| Video | MPEG-2 | MPEG-1 | MPEG-2 |
| Frame NTSC / PAL | 720×480 / 720×576 | 352×240 / 352×288 | 480×480 / 480×576 |
| Video rate | 1000 to 9000 kbit/s | 1150 kbit/s, constant | 500 to 2600 kbit/s, usually 2200 |
| Video buffer | 224 KiB | 40 KiB | 224 KiB |
| Sound | AC-3, 48 kHz, 96 to 448 kbit/s | MPEG layer 2, 44.1 kHz, 224 kbit/s | MPEG layer 2, 44.1 kHz, 64 to 384 kbit/s |
| Pack | 2048 bytes | 2324 bytes | 2324 bytes |
| Shape | 4:3, 16:9 | 4:3 only: a wide picture gets black bars | 4:3, 16:9 |

The video of a Super Video CD has room for the scan information before each picture (the `scan_offset` option of FFmpeg). `dc_vcd` fills it when it writes the disc.

`encode_disc_still(picture, size, format, max_bytes)` makes the elementary stream of a still: one I-picture and the end code. It starts with the best quality and goes down until the picture has at most `max_bytes`. `make_still_stream()` in `dc_vcd` puts it into the packs of a segment item.

## Licence

FFmpeg is LGPL. Read [licensing.md](../licensing.md) before you change the FFmpeg features in `vcpkg.json`.

# DST test vectors

These DST frames and their decoded DSD come from the clean-room description of the DST format that the DST
decoder was written from. A Python decoder and encoder, written from the same description only, made them.
The description's own checks decoded an outside test corpus and these vectors (where FFmpeg supports the frame)
to the same DSD.

| File | Contents |
| --- | --- |
| `*.dst` | The DST frames, one after the other. `dst_test.cpp` has the size of each frame |
| `*.dsd` | The decoded DSD: byte-interleaved by channel, the earliest sample in the most significant bit |

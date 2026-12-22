# HDCD, SACD and DVD-Audio mastering

This document is a plan. It gives the parts of core that make masters in three high-resolution formats: HDCD audio CDs, DSD and SACD masters, and DVD-Audio discs. It also gives the HDCD decoder, which the rip and play paths use. DeckCast Dub uses these parts first. `docs/specs/dsd.md` gives the DSD parts that this plan uses. `docs/specs/ddp.md` gives the CD replication master.

## 1 Rules for all formats

- One master chain. The master is float PCM, or DSD. The effects of `dc_mastering` and `dc_fx` operate on float PCM. For DSD, the effects operate on DXD (352.8 kHz float PCM). The last step changes the master to the format of the disc: dither to 16 bits (CD), HDCD encode (HDCD CD), 24 bits (DVD-Audio) or the sigma-delta modulator (DSD).
- Each output has a check. The program decodes its own output again and compares it with the master. The report gives the difference in dB. A lossless output (MLP, DST, DSD cuts) must be bit-exact.
- Dates and headers follow the rules for the entire app (`docs/specs/disc-storage.md` sections 4.2 and 4.3): the program name and the current date and time are the defaults, and the user can change them.
- Clean-room work only. Use the published standards, the `deckcast/dub-re-*` studies and the descriptions of open programs as sources. Do not copy code from other programs.
- No licensed protection. Core does not make CPPM encryption (DVD-Audio), SACD encryption or the SACD disc mark (PSP). Disc players accept discs without encryption. A pressed SACD needs a licensed facility (section 3.4).

## 2 HDCD

HDCD (High Definition Compatible Digital) puts about 4 more bits of range in a 16-bit CD. A normal player plays the 16 bits. A decoder reads control codes in the low bit of some samples and undoes two processes:

- **Peak extend**: a soft limiter on the loudest 9 dB, which the decoder reverses. It gives about 1 bit.
- **Low-level gain**: a gain on quiet passages in steps, which the decoder reverses. It gives about 3 bits.

The control codes also select a filter for transients. Open decoders identify this code but do not apply it.

### 2.1 Decoder (`dc_dsp`)

Status: done (`deckcast/dsp/hdcd.hpp`, see `docs/modules/dsp.md`). The use in the programs (section 2.2) is not done.

`HdcdDecoder` takes 16-bit PCM (mono or stereo, any rate) and gives 32-bit PCM with about 20 bits of range. It reports for each track: HDCD found, the code formats, peak extend used, the largest gain step, the transient filter code and the rejected codes.

FFmpeg has an HDCD filter (`af_hdcd`), but core's FFmpeg does not have `libavfilter`. Thus core has its own decoder, written from a clean-room description of the format. The output is the same as the output of the FFmpeg filter, bit for bit, on the 14 test vectors of that description. The vectors are too large for the repository: the test runs when `DC_HDCD_VECTORS` names their folder.

### 2.2 Use of the decoder

| Place | Behaviour |
| --- | --- |
| Copy (rip) | The rip stays bit-exact 16-bit, so that AccurateRip and CTDB can verify it. The log and the tags show "HDCD" for each track. An option makes a decoded 24-bit FLAC in addition |
| Explore and the library | Show HDCD on the tracks and the files |
| Players (`dc_audio`) | Decode HDCD files during playback. An option turns this off |
| Audio CD from HDCD files | Write the 16 bits without a change. A change of gain, a fade or a resample removes the codes, so the program tells the user before it does that |

### 2.3 Encoder (mastering)

Status: done (`HdcdEncoder` in `dc_dsp`, see `docs/modules/dsp.md`). The null test with the core decoder is in CI. The FFmpeg filter gives the same output as the core decoder for an encoded file. The mastering chain makes HDCD in place of the dither (`CdEncoding::hdcd`) and checks the result with the decoder (`HdcdCheck`, `check_hdcd()`, see `docs/modules/mastering.md`). The use in the Dub program and the trademark question are not done.

`HdcdEncoder` takes a float master at 44.1 kHz and makes 16-bit HDCD PCM:

1. Low-level gain: find the level of the master in blocks. Select a gain step for quiet blocks. Change the step slowly, as the decoder changes it.
2. Peak extend: apply the soft-limit curve that the decoder reverses exactly. Use it only when the master has peaks above the limit.
3. Quantize to 16 bits. The control codes replace the dither in the low bit of the samples that carry them.
4. Put the control codes in the low bit of the selected samples.

There is no public encoder, so the curves and the packet format come from the decoder. The encoder is correct when the decoder gives the master back within the 20-bit noise floor. Tests: the null test with the core decoder and with the FFmpeg filter, a 16-bit check (a normal player gets a correct CD), and the level of the codes on a player without a decoder.

Open item: "HDCD" is a trademark. Before release, find out if Dub can use the name or must say "HDCD-compatible". Record the result in this section.

The output goes to the CD path: write the disc, WAV and CUE, or a DDP fileset (`docs/specs/ddp.md`).

## 3 DSD and SACD

### 3.1 DSD master

The master is DSF or DSDIFF files, or PCM through the modulator (`docs/specs/dsd.md` section 5).

- Track markers and index markers are on SACD frames (1/75 s). DSD64 has 4704 bytes for each channel in a frame.
- A cut on a frame edge copies the DSD bits without a change.
- A fade, a gain or an effect changes only its region. The program converts the region to DXD, applies the change, modulates it to DSD again and joins it to the DSD bits at the two ends.

Status: the region edit is done (`deckcast/dsp/dsd_edit.hpp`, see `docs/modules/dsp.md`). A join adds less than 3e-5 of full scale below 20 kHz. The project of an SACD album, with its clips, tracks, index points and text, its rules check (the verifier of `dub-re-psa`) and its project file are done in `dc_sacd` (see `docs/modules/sacd.md`). The render of the areas is done too (`deckcast/sacd/render.hpp`): DSD cuts on frames keep their bits, DST is decoded, PCM goes through PCM to DSD, and the gain and the fades of each clip use the region edit. The DSD project in Dub is not done.

### 3.2 DSDIFF Edited Master

The output for an SACD authoring facility is a DSDIFF Edited Master: a DSDIFF file with the DSD audio, the markers (the table of contents), the text of the album and the tracks, and a unique ID. `dc_formats` adds the marker chunks and the ID chunk to the DSDIFF writer.

Status: done in `dc_formats` (`DsdiffMetadata`, `encode_dsdiff`, `read_dsdiff_metadata`).

### 3.3 DST encoder

DST is the lossless compression of SACD (MPEG-4 Audio DST, ISO/IEC 14496-3). A multi-channel area must use DST. A stereo area can use DST. There is no open encoder, so core gets one from the standard:

- Frames of 1/75 s. For each channel: a prediction filter, a probability table and an arithmetic coder.
- The encoder selects the filters for each frame. The first version uses fixed choices. Later versions search for smaller frames.
- The DST decoder (`docs/specs/dsd.md`, order of work step 5) checks each frame. The result must be bit-exact.

The benchmarks measure the encoder and the decoder for stereo and 5.1 DSD64.

Status: done in `dc_dsp` (`DstEncoder`, see `docs/modules/dsp.md`): one filter and one table for each channel and frame, with a check decode of each frame. A search for smaller frames (segments, more filters) is not done.

### 3.4 Scarlet Book image

Status: the reader is done (`dc_fs`, `read_sacd`, see `docs/modules/fs.md`). It reads unencrypted images and gives the tracks as DSD or as DST frames. The writer is done in `dc_sacd` (`write_sacd_image`, see `docs/modules/sacd.md`): a plain DSD or DST stereo area and a DST multi-channel area, with the DST encoder of `dc_dsp`. The layout follows the documents of the format.

Core writes an SACD image without encryption: the master TOC, the area TOCs, the text, the ISRCs and the audio sectors (plain DSD or DST). The rule checker of `dub-re-psa` (MECHANICS.md, "Verifier") checks the project first.

The image is for archives, for players that play SACD image files, and for the check of the reader. It is not a cutting master. A pressing plant needs a cutting master and the disc mark, which only licensed tools make. Thus for a pressed SACD, Dub gives the DSDIFF Edited Master (section 3.2) and the DDP fileset of the CD layer to the facility.

### 3.5 Other outputs from a DSD master

- The CD layer of a hybrid disc: DSD to PCM (`docs/specs/dsd.md` section 3), cut on the SACD frames, then the CD path (DDP, CUE or the disc). One SACD frame is one CD sector (588 samples).
- An SA-CD audio DVD: DSF files on a DVD (`docs/specs/dsd.md` section 6).
- DSF and DSDIFF files for each track, and FLAC through DSD to PCM.

## 4 DVD-Audio

A DVD-Audio disc has an `AUDIO_TS` folder. Core writes it:

- `AUDIO_TS.IFO` (the audio manager), `ATS_nn_0.IFO` (the title sets) and `ATS_nn_m.AOB` (the audio objects), with the `.BUP` copies.
- The simple audio manager (SAMG) for players that read only that part.
- Album and track text, and still pictures for each track.
- An optional `VIDEO_TS` part, so that DVD-Video players can also play the disc (a hybrid disc). The `VIDEO_TS` part comes from the DVD authoring of Dub.

Audio:

| Format | Limits |
| --- | --- |
| LPCM | 16, 20 or 24 bits. 44.1 to 192 kHz for 1 or 2 channels. Up to 96 kHz for 6 channels. Two channel groups can have different rates and bits. The total is at most 9.6 Mbit/s |
| MLP | Lossless compression, which DVD-Audio needs for 6 channels at 96 kHz. FFmpeg in core has an MLP encoder (`dc_media`). FFmpeg marks it as experimental, so each MLP track is decoded again and must be bit-exact |

The program selects LPCM when it fits the bit rate and MLP when it does not. The user can select MLP for all tracks.

The `dub-re-dvda` study is for DVD-Video menus, not for DVD-Audio. The open program dvda-author and its public notes on the AOB and IFO layout are a source for the descriptions. Do not copy its code.

The disc image is ISO 9660 and UDF (`docs/specs/disc-storage.md`). Then Dub writes it to a DVD-R, or saves the image.

## 5 Order of work

1. HDCD decoder, its tests and its use in Copy, Explore and the players.
2. DSDIFF marker and ID chunks, and the DSDIFF Edited Master.
3. DSD editing on SACD frames, with the DXD regions. This needs PCM to DSD (`docs/specs/dsd.md` step 4).
4. HDCD encoder.
5. DVD-Audio: `AUDIO_TS` with LPCM, then MLP, then the hybrid disc.
6. DST decoder (done: `dsp::DstDecoder`), then the DST encoder.
7. The Scarlet Book image writer, with the rule checker.

## 6 Sources

- HDCD: the Hydrogenaudio wiki page on HDCD, the FFmpeg `af_hdcd` documentation, and libhdcd. Each gives the behaviour of the decoder.
- DSD: ISO/IEC 14496-3 (DST), the DSDIFF 1.5 specification, `deckcast/dub-re-psa` MECHANICS.md.
- DVD-Audio: the dvda-author project notes on the AOB, IFO and UDF layout, and the DVD Forum DVD-Audio book where it is available.

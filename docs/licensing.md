# Licensing

## Core

Core is free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later). The full text is in [LICENSE](../LICENSE).

A commercial licence is also available. It permits use of core in a closed-source product. For terms, contact [Neo-Desktop](https://github.com/Neo-Desktop) on GitHub.

## Dependencies

The About box of each program shows the licence and the notice text of each dependency. The build makes the list from the vcpkg packages. See [about.md](about.md).

The default build uses only libraries with permissive or LGPL licences. The commercial build can then use the same set.

1. Put each GPL-only library behind a CMake option that is OFF by default.
2. Keep these options OFF in the commercial build.
3. Link LGPL libraries, such as FFmpeg, as shared libraries.

The vcpkg FFmpeg build has only LGPL features: `avcodec`, `avformat`, `swresample`, `mp3lame`, `opus` and `vorbis`. Do not add the `gpl` or `nonfree` features. The Windows triplets link FFmpeg as DLLs. The default Linux and macOS triplets link it statically. That is correct for the GPL build. A commercial build on Linux or macOS must use a dynamic triplet, for example `x64-linux-dynamic`.

TagLib (`dc_tags`) has two licences: LGPL-2.1 or MPL-1.1. The commercial build uses it under MPL-1.1. MPL-1.1 permits static linking. If you change a TagLib source file, you must publish the changed file under MPL-1.1.

Chromaprint (`dc_analysis`, option `DC_WITH_CHROMAPRINT`) has the LGPL-2.1 licence. The vcpkg port uses the FFT of FFmpeg, and the `FetchContent` build uses KissFFT (BSD). Never build it with FFTW, which has the GPL licence. A commercial build links it as a shared library, as for FFmpeg.

SQLite (`dc_db`) is in the public domain. It has no licence conditions.

libebur128 (`dc_dsp`) has the MIT licence. Keep its copyright notice with the program.

xxHash (`dc_base`, for XXH3) has the BSD-2-Clause licence. Keep its copyright notice with the program.

BLAKE3 (`dc_assets`) has the choice of CC0 1.0, Apache-2.0, or Apache-2.0 with the LLVM exception. Core uses it under CC0, which has no conditions.

pugixml (`dc_exchange`) has the MIT licence. Keep its copyright notice with the program.

OpenSSL 3 (`dc_backup`, `dc_client`, `dc_net` and `dc_server`) has the Apache-2.0 licence, which is compatible with GPL-3.0. Keep its licence and notices with the program.

zlib (`dc_db`, for the database archive) has the zlib licence. It has no conditions for a binary program; do not show a changed copy as the original.

bzip2 (`dc_fs`, for bzip2 chunks of DMG images) has the bzip2 licence, which is like the BSD licence. Keep its copyright notice with the program.

liblzma of XZ Utils (`dc_fs`, for LZMA chunks of DMG images) has the 0BSD licence. It has no conditions.

zstd (`dc_fs`, for zstd blocks of SquashFS images) has the BSD-3-Clause licence. Keep its copyright notice with the program.

libarchive (`dc_fs`, for the archive reader: ZIP, 7z, RAR, TAR and more) has the BSD-2-Clause licence. Keep its copyright notice with the program. It uses zlib, bzip2, liblzma, LZ4 (BSD-2-Clause), zstd (BSD-3-Clause), libxml2 (MIT, for XAR) and OpenSSL (Apache-2.0, for encrypted ZIP files).

LZFSE (`dc_fs`, for LZFSE chunks of DMG images) has the BSD-3-Clause licence. Keep its copyright notice with the program. On macOS, the compression library of the system is used.

libcurl (`dc_net`) has the curl licence, which is like the MIT licence. Keep its copyright notice with the program. libcurl uses a TLS library. The vcpkg port selects it for each platform; on Linux it is OpenSSL (Apache-2.0). Check the licence of the TLS library of each platform before the commercial release.

Drogon (`dc_server`, `DC_WITH_SERVER`, OFF by default) has the MIT licence, and its network library Trantor has the BSD-3-Clause licence. Keep their copyright notices with the program. They use c-ares (MIT), JsonCpp (public domain or MIT), Brotli (MIT), zlib, OpenSSL (Apache-2.0) and, on Linux, libuuid (BSD-3-Clause).

The data of the metadata services has its own terms. The AcoustID database (`dc_library`, `AcoustIdMirror`) has the CC BY-SA 3.0 licence, and its links to MusicBrainz IDs are CC0: name AcoustID where the program shows the data. The AcoustID logo (`dc_ui`, `acoustid_logo.cpp`) comes from the AcoustID server source, which has the MIT licence: keep its notice (`libs/ui/third_party/acoustid-logo/LICENSE`, also in the About box). The AcoustID web service is free for open-source programs; a commercial program can need a paid plan. Read its terms before the commercial release. MusicBrainz core data is CC0. The images of the Cover Art Archive belong to their owners. Discogs data comes under the API terms of Discogs. Read these terms before the commercial release.

PFFFT (`dc_dsp`) has the FFTPACK licence, which is like the BSD licence. Its source comes from the maintained fork on GitHub (`marton78/pffft`). The licence, with the copyright notices of Julien Pommier, Hayati Ayguen and Dario Mambro, is in `ports/pffft/copyright`. Keep its copyright notice and licence text with the program, and do not use the names of NCAR or UCAR to promote the product.

The `dc_ui` toolkit uses these libraries. All of them are permitted in the GPL build and in the commercial build:

- ThorVG (MIT) draws the shapes. Keep its copyright notice with the program.
- FreeType (FreeType Licence, a BSD-style licence) reads the fonts. The documentation of the product must say that the program uses FreeType.
- HarfBuzz (MIT) shapes the text. Keep its copyright notice with the program.
- stb_image and stb_image_write (public domain or MIT) decode JPEG and PNG images, such as album covers, and write PNG files.
- Xlib (libX11, MIT) is the X11 window backend on Linux. It comes with the operating system.
- The Archivo font (SIL Open Font License 1.1) is built into `dc_ui`. Keep `libs/ui/fonts/OFL.txt` with the program. Do not sell the font by itself, and do not give a changed version of the font the name "Archivo".
- libdbus (Academic Free License 2.1 or GPL 2.0 or later) gives the file dialogs of the Linux desktop through the FileChooser portal. `dc_ui` loads it at run time. It comes with the operating system.
- AccessKit (MIT or Apache-2.0) connects the windows to the screen readers. CMake downloads its prebuilt static library. Keep its copyright notice with the program.

`dc_stems` (`DC_WITH_STEMS`, OFF by default) uses ONNX Runtime (MIT). Keep its copyright notice and `ThirdPartyNotices.txt` from the ONNX Runtime package with the program.

The model weights of `dc_stems` are not in the source code of core. The `stem-models` release of core redistributes `htdemucs.onnx` and `UVR-MDX-NET-Inst_HQ_4.onnx`, and `dc_stems` downloads them from there (see [modules/stems.md](modules/stems.md)):

- HT-Demucs: the Demucs code is MIT. The Demucs repository gives no licence for the pretrained weights. Users of the Hugging Face page of HTDemucs ask if the weights are for research only. The author has not answered.
- MDX-Net of Ultimate Vocal Remover: the UVR code is MIT. The UVR README asks developers who use the models to honour the MIT licence and to give credit to UVR and its developers. The model files have no licence file of their own.

The release notes and the product must give credit to Demucs (Meta AI Research) and to Ultimate Vocal Remover. The commercial build must not use the weights without a licence that permits commercial use. Get a clear licence from the owners first.

The server back ends of `dc_db` are OFF by default. Their client libraries:

- MariaDB Connector/C (`DC_WITH_MYSQL`) is LGPL-2.1. The commercial build must link it as a shared library. Do not use the MySQL client library (libmysqlclient): it is GPL-only.
- libpq (`DC_WITH_POSTGRESQL`) has the PostgreSQL licence, which is permissive.
- Firebird (`DC_WITH_FIREBIRD`): dc_db does not link fbclient and contains no Firebird code. It declares the documented C API itself and loads fbclient when the program runs. fbclient and the embedded engine have the Initial Developer's Public License and the InterBase Public License, which are like MPL-1.1. A product can ship the unchanged Firebird files next to the program, with their licence texts, or tell the user to install the Firebird client.
- ODBC (`DC_WITH_SQLSERVER`) is part of Windows. On Linux and macOS, unixODBC is LGPL-2.1: link it as a shared library in the commercial build. The SQL Server ODBC driver of Microsoft has its own licence. The user installs it; products do not ship it.

NDI (`dc_ndi`, `DC_WITH_NDI`): the NDI SDK and the NDI runtime have the NDI licence of Vizrt NDI AB. They are royalty-free for commercial products, but they are not open source. Core contains no NDI binary and no NDI SDK file. `libs/ndi/src/ndi_api.hpp` declares the part of the NDI C API that `dc_ndi` uses. These declarations follow the NDI SDK headers, which have the MIT licence; keep the notice in that file. `dc_ndi` loads the NDI runtime when the program runs. Before a release with NDI:

1. The copyright holder adds a GPL exception that permits the GPL build to load the NDI runtime, because the runtime is not free software.
2. The product follows the NDI licence and the NDI brand guidelines, for example the notice "NDI® is a registered trademark of Vizrt NDI AB" in the product and its documentation.
3. The product tells the user to install the NDI Runtime, or ships the unchanged runtime files as the NDI licence permits.
4. The NDI Advanced SDK needs a vendor ID from NDI. `dc_ndi` uses only the standard SDK.

Current GPL-only option: `DC_WITH_LINK` (Ableton Link).

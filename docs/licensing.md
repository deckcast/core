# Licensing

## Core

Core is free software under the GNU General Public License, version 3 or later (GPL-3.0-or-later). The full text is in [LICENSE](../LICENSE).

A commercial licence is also available. It permits use of core in a closed-source product. For terms, contact [Neo-Desktop](https://github.com/Neo-Desktop) on GitHub.

## Dependencies

The default build uses only libraries with permissive or LGPL licences. The commercial build can then use the same set.

1. Put each GPL-only library behind a CMake option that is OFF by default.
2. Keep these options OFF in the commercial build.
3. Link LGPL libraries, such as FFmpeg, as shared libraries.

The vcpkg FFmpeg build has only LGPL features: `avcodec`, `avformat`, `swresample`, `mp3lame`, `opus` and `vorbis`. Do not add the `gpl` or `nonfree` features. The Windows triplets link FFmpeg as DLLs. The default Linux and macOS triplets link it statically. That is correct for the GPL build. A commercial build on Linux or macOS must use a dynamic triplet, for example `x64-linux-dynamic`.

TagLib (`dc_tags`) has two licences: LGPL-2.1 or MPL-1.1. The commercial build uses it under MPL-1.1. MPL-1.1 permits static linking. If you change a TagLib source file, you must publish the changed file under MPL-1.1.

SQLite (`dc_db`) is in the public domain. It has no licence conditions.

libebur128 (`dc_dsp`) has the MIT licence. Keep its copyright notice with the program.

pugixml (`dc_exchange`) has the MIT licence. Keep its copyright notice with the program.

libcurl (`dc_net`) has the curl licence, which is like the MIT licence. Keep its copyright notice with the program. libcurl uses a TLS library. The vcpkg port selects it for each platform; on Linux it is OpenSSL (Apache-2.0). Check the licence of the TLS library of each platform before the commercial release.

The data of the metadata services has its own terms. MusicBrainz core data is CC0. The images of the Cover Art Archive belong to their owners. Discogs data comes under the API terms of Discogs. Read these terms before the commercial release.

PFFFT (`dc_dsp`) has the FFTPACK licence, which is like the BSD licence. Its source is in `ports/pffft/src`, with the licence in `ports/pffft/copyright`. Keep its copyright notice and licence text with the program, and do not use the names of NCAR or UCAR to promote the product.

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

The model weights of `dc_stems` are not in the source code of core. The `stem-models` release of core redistributes `htdemucs.onnx` and `UVR-MDX-NET-Inst_HQ_3.onnx`, and `dc_stems` downloads them from there (see [modules/stems.md](modules/stems.md)):

- HT-Demucs: the Demucs code is MIT. The Demucs repository gives no licence for the pretrained weights. Users of the Hugging Face page of HTDemucs ask if the weights are for research only. The author has not answered.
- MDX-Net of Ultimate Vocal Remover: the UVR code is MIT. The UVR README asks developers who use the models to honour the MIT licence and to give credit to UVR and its developers. The model files have no licence file of their own.

The release notes and the product must give credit to Demucs (Meta AI Research) and to Ultimate Vocal Remover. The commercial build must not use the weights without a licence that permits commercial use. Get a clear licence from the owners first.

The server back ends of `dc_db` are OFF by default. Their client libraries:

- MariaDB Connector/C (`DC_WITH_MYSQL`) is LGPL-2.1. The commercial build must link it as a shared library. Do not use the MySQL client library (libmysqlclient): it is GPL-only.
- libpq (`DC_WITH_POSTGRESQL`) has the PostgreSQL licence, which is permissive.
- Firebird (`DC_WITH_FIREBIRD`): dc_db does not link fbclient and contains no Firebird code. It declares the documented C API itself and loads fbclient when the program runs. fbclient and the embedded engine have the Initial Developer's Public License and the InterBase Public License, which are like MPL-1.1. A product can ship the unchanged Firebird files next to the program, with their licence texts, or tell the user to install the Firebird client.
- ODBC (`DC_WITH_SQLSERVER`) is part of Windows. On Linux and macOS, unixODBC is LGPL-2.1: link it as a shared library in the commercial build. The SQL Server ODBC driver of Microsoft has its own licence. The user installs it; products do not ship it.

Current GPL-only option: `DC_WITH_LINK` (Ableton Link).

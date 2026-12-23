# Contributing

## Code rules

1. Write C++20. Format the code with the `.clang-format` file: `clang-format -i <files>`.
2. Put a `///` summary on the line above each function, in headers, sources and tests. The summary tells what the function does, in one or two sentences.
3. CI runs `tools/check_doc_summaries.py libs`. The check fails when a function has no summary. It does not read the text of raw string literals, for example SQL.
4. Put `// SPDX-License-Identifier: GPL-3.0-or-later` at the top of each source file.
5. Add tests for each new function. Use the `unit` label unless the test needs hardware or the internet.
6. Put each new library in a kit in `cmake/Kits.cmake`. CI and the configure step stop when a library uses a kit that its kit must not use. See [kits.md](kits.md).
7. Add a benchmark for new hot-path code (audio thread, DSP, decoding, analysis, database queries). See [benchmarks.md](benchmarks.md).
8. Use the short number types of `deckcast/base/types.hpp`: `s8`, `s16`, `s32`, `s64`, `u8`, `u16`, `u32`, `u64`, `usize`, `f32`, `f64` and `bool`. Do not use `std::int32_t`, `std::uint8_t`, `std::size_t` and the other long names. All code uses them: libraries, tests, benchmarks and examples. Keep `int` and `long double`.

## Documentation rules

1. Write technical documents in simple, clear English: short sentences, active voice, one instruction in each sentence.
2. Keep each README to a short overview. Put the details in `docs/`.
3. Each library has a document in `docs/modules/`.

## Clean-room rules

The `*-re-*` repositories are studies of other programs. Their MECHANICS sheets cite decompiled addresses. Obey these rules when you port from them:

1. Port only code that a MECHANICS sheet marks as own work ("own" or "added").
2. Keep values from the original programs (timings, defaults, curves) in the product repositories. Core takes them as parameters.
3. Do not put addresses, decompiler names or form names in core code, comments or documents.
4. Do not put vendor secrets in core. This includes database keys.
5. Do not load vendor binaries or data files from core.
6. Implement interchange formats from public documentation, and put the source link in the module document.
7. In each pull request, state which reference repository you port from, if any, and confirm rules 1 to 6.

## Contributor licence agreement

Core has a commercial licence beside the GPL. Only the copyright holder can give a commercial licence. Each contributor from outside the project must sign the DeckCast contributor licence agreement (CLA) before a maintainer merges their pull request. Read [cla/README.md](cla/README.md).

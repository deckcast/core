# PFFFT overlay port

This folder is a vcpkg overlay port for PFFFT 1.0.0. `vcpkg-configuration.json` adds it. The original Bitbucket repository of PFFFT is deactivated, so the port in the vcpkg registry cannot download the source.

- `src/pffft.c` and `src/pffft.h` come from commit `02fe7715a5bf8bfd914681c53429600f94e0f536` (tag `v1.0.0`) of `https://bitbucket.org/jpommier/pffft`. `src/pffft.c` has the patch `fix-invalid-command.patch` of the vcpkg port applied. There are no other changes.
- `CMakeLists.txt` and `copyright` come from the vcpkg port.
- The licence is the FFTPACK licence, which is like the BSD licence. It is in `copyright` and at the start of each source file.

Builds without vcpkg (`DC_FETCH_DEPS=ON`) compile the same `src/pffft.c`.

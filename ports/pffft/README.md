# PFFFT overlay port

This folder is a vcpkg overlay port for PFFFT 1.3.2. `vcpkg-configuration.json` adds it. The original Bitbucket repository of PFFFT is deactivated, so the port in the vcpkg registry cannot download the source.

- The source comes from the maintained fork at `https://github.com/marton78/pffft`: commit `74d3570c5f291814454447888ae6bcc4d986b4e3` (tag `v1.3.2`). There are no patches.
- The port builds the single precision library `PFFFT` only. It does not build double precision, `PFFASTCONV` or `PFDSP`.
- The CMake package is `pffft`, and the target is `PFFFT::PFFFT`. The header is `<pffft/pffft.h>`.
- The licence is the FFTPACK licence, which is like the BSD licence. `copyright` is `LICENSE.txt` of the fork.

Builds without vcpkg (`DC_FETCH_DEPS=ON`) get the same commit with FetchContent. To update PFFFT, change the commit in `portfile.cmake` and in `cmake/Dependencies.cmake` together.

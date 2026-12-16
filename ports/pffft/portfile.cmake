# Overlay port of PFFFT 1.3.2, from the maintained fork of Marton Danoczy on GitHub. The vcpkg port
# downloads version 1.0.0 from Bitbucket, but the Bitbucket workspace of PFFFT is deactivated
# (HTTP 410). vcpkg_from_git gets the commit of tag v1.3.2: git checks the commit hash, so a SHA512
# of an archive is not necessary. Keep REF the same as the GIT_TAG in cmake/Dependencies.cmake.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_git(
    OUT_SOURCE_PATH SOURCE_PATH
    URL https://github.com/marton78/pffft.git
    REF 74d3570c5f291814454447888ae6bcc4d986b4e3 # v1.3.2
)

# DeckCast uses only the single precision FFT. The fork also has double precision, fast
# convolution (PFFASTCONV) and DSP functions (PFDSP); only PFFFT is installed.
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DPFFFT_USE_TYPE_FLOAT=ON
        -DPFFFT_USE_TYPE_DOUBLE=OFF
        -DPFFFT_USE_SIMD=ON
        -DINSTALL_PFFFT=ON
        -DINSTALL_PFFASTCONV=OFF
        -DINSTALL_PFDSP=OFF
        -DPFFFT_BUILD_TESTS=OFF
        -DPFFFT_BUILD_BENCHMARKS=OFF
        -DPFFFT_BUILD_EXAMPLES=OFF
        -DPFFFT_USE_FFTPACK=OFF
        -DPFFFT_USE_BENCH_GREEN=OFF
        -DPFFFT_USE_BENCH_KISS=OFF
        -DPFFFT_USE_BENCH_POCKET=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/pffft)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_install_copyright(FILE_LIST "${CMAKE_CURRENT_LIST_DIR}/copyright")

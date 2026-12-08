# Overlay port of PFFFT 1.0.0. The vcpkg port downloads the source from Bitbucket, but the Bitbucket
# workspace of PFFFT is deactivated (HTTP 410). This port builds the copy in src/: pffft.c and pffft.h
# of commit 02fe7715a5bf8bfd914681c53429600f94e0f536 (tag v1.0.0), with the patch of the vcpkg port
# (fix-invalid-command.patch) applied. The files are in the port folder, so a change to them changes
# the ABI hash of the port and vcpkg builds it again.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

set(SOURCE_PATH "${CURRENT_BUILDTREES_DIR}/src/pffft-1.0.0")
file(REMOVE_RECURSE "${SOURCE_PATH}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/src/pffft.c" "${CMAKE_CURRENT_LIST_DIR}/src/pffft.h"
     "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SOURCE_PATH}")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS_DEBUG
        -DDISABLE_INSTALL_HEADERS=ON
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup()

file(COPY "${CMAKE_CURRENT_LIST_DIR}/copyright" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

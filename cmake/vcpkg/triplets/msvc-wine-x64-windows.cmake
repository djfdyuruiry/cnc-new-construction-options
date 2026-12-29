# x64-windows built with real MSVC through Wine (mstorsjo/msvc-wine),
# from a Linux host. The stock x64-windows triplet requires Visual
# Studio's Developer Prompt (vcvars) on Windows hosts, which is
# unsupported off Windows, so chainload windows.cmake directly and
# point the build at the Wine wrappers instead. See
# https://github.com/mstorsjo/msvc-wine/blob/master/test/test-vcpkg.sh
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE ${VCPKG_ROOT_DIR}/scripts/toolchains/windows.cmake)

set(ENV{CC} /opt/msvc/bin/x64/cl)
set(ENV{CXX} /opt/msvc/bin/x64/cl)
set(ENV{PATH} "/opt/msvc/bin/x64:$ENV{PATH}")

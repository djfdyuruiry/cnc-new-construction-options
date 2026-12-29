# x86-windows-static-md built with real MSVC through Wine
# (mstorsjo/msvc-wine), from a Linux host. Same vcvars problem as the
# x64 triplet, so chainload windows.cmake directly and point the build
# at the Wine wrappers. Values match the stock community triplet
# x86-windows-static-md: dynamic CRT, static library linkage.
set(VCPKG_TARGET_ARCHITECTURE x86)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE ${VCPKG_ROOT_DIR}/scripts/toolchains/windows.cmake)

set(ENV{CC} /opt/msvc/bin/x86/cl)
set(ENV{CXX} /opt/msvc/bin/x86/cl)
set(ENV{PATH} "/opt/msvc/bin/x86:$ENV{PATH}")

- This directory contains custom vcpkg triplets
- Triplets are used to control build behaviour for vcpkg packages

## Triplets

- `uni-osx14.cmake` Virtual triplet to allow using previously built binaries created by installing x64 and arm64 vcpkg triplets separately and merging them together using `lipomerge`
  - Requires `VCPKG_MANIFEST_INSTALL` to be set to `OFF` in cmake variables
  - Sets build target to macOS 14.0
- `arm64-osx14.cmake` and `x64-osx14.cmake` are copies of the normal macOS triplets, locked to a build target of macOS 14.0
- `msvc-wine-x64-windows.cmake` builds x64-windows with real MSVC through Wine (mstorsjo/msvc-wine) from a Linux host; used by `scripts/docker/msvc-wine/entrypoint.sh`
- `msvc-wine-x86-windows-static-md.cmake` is the x86/static-md equivalent, for the remaster DLL builds

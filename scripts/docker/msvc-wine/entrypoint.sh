#!/usr/bin/env bash
# Runs inside the msvc-wine-build image, with the repo bind-mounted at
# /build. Takes a CMake preset name (e.g. msvc-wine-release, msvc-wine-td) to
# configure and build, or smoke/shell. The preset carries the MSVC/Wine
# configuration (see CMakePresets.json). Kept as a COPYed script (last Dockerfile layer) so the
# invocation can be tweaked without rebuilding the toolchain image.
set -eEuo pipefail

preset="${1:-msvc-wine-td}"

# Ubuntu's wine64 package installs no /usr/bin/wine64 (only
# /usr/lib/wine/wine64); /usr/bin/wine is the apploader and picks a
# wow64 prefix, which fails without wine32. Prefer the 64-bit loader.
if [ -x /usr/lib/wine/wine64 ]; then
    wine_bin=/usr/lib/wine/wine64
elif command -v wine64 > /dev/null; then
    wine_bin="$(command -v wine64)"
else
    wine_bin="$(command -v wine)"
fi

# Wine 10 (Ubuntu 26.04) ships wineserver outside PATH.
if command -v wineserver > /dev/null; then
    wineserver_bin="$(command -v wineserver)"
elif [ -x /usr/lib/x86_64-linux-gnu/wine/wineserver ]; then
    wineserver_bin=/usr/lib/x86_64-linux-gnu/wine/wineserver
else
    wineserver_bin=/usr/lib/wine/wineserver
fi

start_wineserver() {
    # The toolchain image only initialised a prefix for root. Initialise
    # this user's prefix first; wineserver -p may report non-zero if a
    # server is already running, which is fine - the cl wrapper works
    # either way.
    mkdir -p "${WINEPREFIX:-$HOME/.wine}"
    "${wine_bin}" wineboot --init || true
    "${wineserver_bin}" -p || true
}

smoke() {
    start_wineserver
    printf '#include <stdio.h>\nint main(void){printf("msvc-wine smoke OK\\n");return 0;}\n' > /tmp/hello.c
    /opt/msvc/bin/x64/cl /Fe/tmp/hello-x64.exe /tmp/hello.c
    "${wine_bin}" /tmp/hello-x64.exe
    rm -f /tmp/hello.c /tmp/hello-x64.exe /tmp/hello-x64.obj
}

build_preset() {
    if [ ! -f /build/CMakeLists.txt ]; then
        echo "ERROR: /build/CMakeLists.txt not found - bind-mount the repo at /build" >&2
        exit 1
    fi

    start_wineserver
    ./scripts/bin/vcpkg --init

    # Ninja defaults to all available cores; only cl.exe runs under
    # Wine, the job scheduling itself is host-side, so no -j needed.
    cmake --preset "${preset}"
    cmake --build --preset "${preset}"

    # Presets use the release preset's binaryDir (build/<presetName>).
    # Remaster presets produce DLLs; standalone presets produce exes
    # staged under td/ or ra/. Release presets build both games.
    local base="build/${preset}/RelWithDebInfo"
    case "${preset}" in
        *remaster*)
            case "${preset}" in
                *td*) check_output "${base}/TiberianDawn.dll" ;;
                *ra*) check_output "${base}/RedAlert.dll" ;;
                *)    check_output "${base}/TiberianDawn.dll" "${base}/RedAlert.dll" ;;
            esac ;;
        *)
            case "${preset}" in
                *td*) check_output "${base}/td/nco-td.exe" ;;
                *ra*) check_output "${base}/ra/nco-ra.exe" ;;
                *)    check_output "${base}/td/nco-td.exe" "${base}/ra/nco-ra.exe" ;;
            esac ;;
    esac
}

check_output() {
    local missing=""
    local expected
    for expected in "$@"; do
        if [ -f "/build/${expected}" ]; then
            echo "Built: /build/${expected}"
        else
            missing="${missing} ${expected}"
        fi
    done
    if [ -n "${missing}" ]; then
        echo "ERROR: not produced:${missing}" >&2
        exit 1
    fi
}

case "${preset}" in
    smoke) smoke ;;
    shell) start_wineserver; exec bash ;;
    msvc-wine-release|msvc-wine-td|msvc-wine-ra|msvc-wine-remaster|msvc-wine-td-remaster|msvc-wine-ra-remaster)
        build_preset ;;
    *) echo "Unknown preset: ${preset} (msvc-wine-release|msvc-wine-td|msvc-wine-ra|msvc-wine-remaster|msvc-wine-td-remaster|msvc-wine-ra-remaster|smoke|shell)" >&2; exit 1 ;;
esac

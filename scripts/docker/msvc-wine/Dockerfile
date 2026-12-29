##
# MSVC toolchain image: MSVC + Windows SDK unpacked under Wine, via
# https://github.com/mstorsjo/msvc-wine . Local-only image: MSVC is not
# redistributable, do not publish it.
#
# Layer order is deliberate: the large download (vsdownload.py) is its
# own layer, before install.sh and before any NCO build-image layers,
# so tweaking the build image / entrypoint never re-downloads MSVC.
# The download itself is cached with a BuildKit cache mount, so even a
# re-run of this layer reuses previously fetched payloads.
#
# Pinned to VS 2022 / MSVC 17.14 / SDK 10.0.26100 to match the win10 VM
# (see wine-msvc-plan.md). Do not bump MSVC_VERSION without recording
# the version difference as a known confound.
##
FROM ubuntu:26.04

ARG MSVC_WINE_REF=38ecd7f1e1d8a0d247e68e1c35499ae089b4fe02
ARG MSVC_VERSION=17.14
ARG SDK_VERSION=10.0.26100

RUN apt-get update && \
    apt-get install -y git wine64 python3 msitools ca-certificates && \
    apt-get clean -y && \
    rm -rf /var/lib/apt/lists/*

# Initialize the wine environment. Wait until the wineserver process has
# exited before closing the session, to avoid corrupting the wine prefix.
RUN $(command -v wine64 || command -v wine || false) wineboot --init && \
    while pgrep wineserver > /dev/null; do sleep 1; done

# Fetch msvc-wine at the pinned commit (fetch by SHA, not a branch, so
# the layer cache key is the exact upstream state).
RUN git init /tmp/msvc-wine && \
    git -C /tmp/msvc-wine remote add origin https://github.com/mstorsjo/msvc-wine.git && \
    git -C /tmp/msvc-wine fetch --depth 1 origin "${MSVC_WINE_REF}" && \
    git -C /tmp/msvc-wine checkout FETCH_HEAD && \
    git -C /tmp/msvc-wine log --oneline -1

WORKDIR /opt/msvc

# Large download first: stage the upstream helpers, then download and
# unpack MSVC + SDK. install.sh is a separate layer below so a change
# to it (or to anything after) does not re-download.
RUN cp /tmp/msvc-wine/lowercase /tmp/msvc-wine/fixinclude \
        /tmp/msvc-wine/install.sh /tmp/msvc-wine/vsdownload.py \
        /tmp/msvc-wine/msvctricks.cpp . && \
    mkdir -p wrappers && \
    cp -a /tmp/msvc-wine/wrappers/. wrappers/

RUN --mount=type=cache,target=/msvc-cache,sharing=locked \
    PYTHONUNBUFFERED=1 ./vsdownload.py --accept-license \
        --cache /msvc-cache \
        --msvc-version "${MSVC_VERSION}" \
        --sdk-version "${SDK_VERSION}" \
        --architecture host x64 x86 \
        --dest /opt/msvc

# Lowercase headers/libs, install the cl/rc wrappers in bin/{x64,x86},
# and build msvctricks.exe as an install-time smoke test.
RUN ./install.sh /opt/msvc && \
    cp -f /tmp/msvc-wine/msvcenv-native.sh . && \
    rm -f lowercase fixinclude install.sh vsdownload.py && \
    rm -rf wrappers /tmp/msvc-wine

# Smoke test: compile and run a hello-world with the x64 wrapper, using
# a persistent wineserver as upstream's Dockerfile.hello does.
RUN printf '#include <stdio.h>\nint main(void){printf("msvc-wine smoke OK\\n");return 0;}\n' > /tmp/hello.c && \
    WINESERVER="$(command -v wineserver || echo /usr/lib/x86_64-linux-gnu/wine/wineserver)" && \
    "${WINESERVER}" -p && \
    $(command -v wine64 || command -v wine || false) wineboot && \
    /opt/msvc/bin/x64/cl /Fe/tmp/hello-x64.exe /tmp/hello.c && \
    $(command -v wine64 || command -v wine || false) /tmp/hello-x64.exe && \
    "${WINESERVER}" -k && \
    rm -f /tmp/hello.c /tmp/hello-x64.exe /tmp/hello-x64.obj

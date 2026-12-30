##
# MSVC toolchain + NCO build image, via https://github.com/mstorsjo/msvc-wine
# (real MSVC through Wine). Local-only image: MSVC is not redistributable.
#
# Multi-stage: the toolchain stage downloads and unpacks MSVC + Windows
# SDK; the build stage layers the NCO build deps and entrypoint on top
# of it. Layer order is deliberate: the large vsdownload.py download is
# its own layer (with a BuildKit cache mount), before install.sh and
# before any build-stage layers, so tweaking the entrypoint never
# re-downloads MSVC. Docker layer caching handles rebuilds - there are
# no SKIP_* flags.
#
# Aligned with the github CI windows-2025 runner (VS 2026 / MSVC 14.52 / SDK
# 10.0.26100): MSVC_VERSION=latest tracks the runner's default toolset.
##
FROM ubuntu:26.04 AS toolchain

ARG MSVC_WINE_REF=38ecd7f1e1d8a0d247e68e1c35499ae089b4fe02
ARG MSVC_VERSION=latest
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

##
# NCO build image on top of the toolchain stage. Mirrors
# scripts/docker/ubuntu.Dockerfile, but the toolchain is MSVC through
# Wine instead of clang. The repo itself is bind-mounted at /build by
# scripts/docker/msvc-wine/build.sh (not copied), so local uncommitted
# changes are built.
##
FROM toolchain AS build

# winbind is deliberately not installed: the entrypoint configures with
# -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded, so no mspdbsrv.exe
# (separate-PDB) is needed. Add it back only if Debug testing shows
# Embedded is insufficient.
RUN apt-get update && \
    apt-get install -y git build-essential cmake ninja-build pkg-config python3 unzip zip imagemagick ca-certificates && \
    apt-get clean -y && \
    rm -rf /var/lib/apt/lists/*

ARG UID=1000
ARG GID=1000

RUN usermod -u ${UID} ubuntu \
  && groupmod -g ${GID} ubuntu \
  && mkdir /build \
  && chown ubuntu:ubuntu /build

WORKDIR /build
USER ubuntu

ENV WINEDEBUG="-all"

# Last layer: the in-container build script. Editing the configure
# invocation only invalidates this COPY, not the apt layer above.
# No chmod layer: the host file is +x and COPY preserves that.
COPY --chown=ubuntu:ubuntu scripts/docker/msvc-wine/entrypoint.sh /usr/local/bin/msvc-entrypoint.sh

ENTRYPOINT ["/usr/local/bin/msvc-entrypoint.sh"]
CMD ["build"]

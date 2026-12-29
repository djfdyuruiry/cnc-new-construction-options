##
# NCO build image on top of the msvc-wine toolchain image.
# Mirrors scripts/docker/ubuntu.Dockerfile, but the toolchain is
# MSVC through Wine instead of clang. The repo itself is bind-mounted
# at /build by scripts/docker/msvc-wine/build.sh (not copied), so local
# uncommitted changes are built. Build deps and the entrypoint are the
# only things here: tweaking them never rebuilds the toolchain image.
##
ARG MSVC_WINE_IMAGE=nco-msvc-wine:latest
FROM ${MSVC_WINE_IMAGE}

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

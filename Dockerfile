#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# One node, built from this tree, for the quickstart stack (docker-compose.yml, docker/up.sh --build).

FROM debian:trixie-slim AS build

# The package lists stay: Dannan's Boost step installs its own build dependencies (debhelper among them), and this
# stage is not shipped.
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        curl \
        git \
        liblua5.4-dev \
        libnghttp2-dev \
        libssl-dev \
        libyaml-cpp-dev \
        pkg-config \
        zlib1g-dev

# Dannan, the stack's network layer, at the release CMakeLists.txt pins: library only, after the stack's Boost.
ARG DANNAN_TAG=0.15.0
RUN git clone --quiet --depth 1 --branch "${DANNAN_TAG}" https://github.com/tomdionysus/dannan.git /dannan-src \
    && /dannan-src/tools/ci.sh boost \
    && cmake -S /dannan-src -B /dannan-build -DCMAKE_BUILD_TYPE=Release -DDANNAN_BUILD_TOOLS=OFF \
    && cmake --build /dannan-build -j"$(nproc)" \
    && cmake --install /dannan-build \
    && rm -rf /dannan-src /dannan-build

WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
COPY scripts ./scripts

# CMake needs packaging/, config/ and fuzz/ at configure time, though the image copies the
# binary out rather than installing.
COPY packaging ./packaging
COPY config ./config
COPY LICENSE ./

# One compiler per 1.5 GB of available memory, at most one per core: a release build of the
# HTTPS and JSON code takes about a gigabyte per job, and a Docker VM is often 8 GB.
RUN jobs=$(awk '/MemAvailable/ { print int($2 / 1500000) }' /proc/meminfo); \
    [ "${jobs}" -ge 1 ] || jobs=1; \
    [ "${jobs}" -le "$(nproc)" ] || jobs=$(nproc); \
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"${jobs}"

# The node. The last stage, so a plain `docker build` makes it.
FROM debian:trixie-slim AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        liblua5.4-0 \
        libnghttp2-14 \
        libssl3 \
        libyaml-cpp0.8 \
        zlib1g \
    && rm -rf /var/lib/apt/lists/*

COPY --from=build /usr/local/lib/libdannan.so* /usr/local/lib/
RUN ldconfig

COPY --from=build /src/build/athenasip /usr/local/bin/athenasip

# The server's configuration directory. Mount one over this.
RUN mkdir -p /root/.athenasip
COPY config/config.example.yaml /root/.athenasip/config.yaml

# SIP over UDP and TCP, WebSocket, and the admin API.
EXPOSE 5060/udp 5060/tcp 9500/tcp 8080/tcp

# The RTP range the builtin relay allocates from.
EXPOSE 22000-23000/udp

ENTRYPOINT ["/usr/local/bin/athenasip"]

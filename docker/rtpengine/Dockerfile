#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# rtpengine from Debian's own package, for amd64 and arm64, with Debian's security updates as of the build: the
# quickstart, the interop fixture and test/e2e build it here. Userspace forwarding only; no kernel module.
#
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends rtpengine-daemon iproute2 \
    && rm -rf /var/lib/apt/lists/*
ENTRYPOINT []

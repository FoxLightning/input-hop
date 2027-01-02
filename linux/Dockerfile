# The Linux build for ../build.sh. The package works on this system and on newer ones.
# Not older: Ubuntu 24.04 has no Plasma 6, and libei 1.3 in Debian 13 crashes when the desktop closes the connection.
# The number is ubuntu:26.04 for x86-64. By name alone, Docker may take the one for ARM on a Mac.
FROM ubuntu@sha256:59ece4bf6b7ecc5850550e13c2703fd252715fa4b0108bddb402651f68274c4c
RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential ca-certificates cmake file ninja-build pkg-config \
        fuse3 libei-dev libeis-dev libfuse3-dev libwayland-dev qt6-base-dev wayland-protocols \
    && rm -rf /var/lib/apt/lists/*

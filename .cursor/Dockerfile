# Cloud Agent base image for the rebecca_drivers project.
#
# This project develops out-of-tree Linux kernel modules, device-tree overlays,
# and userspace/Python services for a Raspberry Pi CM5 (BCM2712, aarch64) board.
# The image ships the host build tools plus an aarch64 cross toolchain so agents
# can compile device-tree overlays, the userspace daemon, and cross-compile the
# kernel modules (against a Raspberry Pi kernel tree prepared on demand).
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        git \
        make \
        build-essential \
        device-tree-compiler \
        gcc-aarch64-linux-gnu \
        bc \
        bison \
        flex \
        libssl-dev \
        libi2c-dev \
        python3 \
        python3-pip \
        python3-venv \
    # uv drives the Python (uv.lock) projects in the repository.
    && pip3 install --no-cache-dir --break-system-packages uv \
    && rm -rf /var/lib/apt/lists/*

# ubuntu:24.04 already ships a non-root "ubuntu" user (UID 1000); run as it.
USER ubuntu

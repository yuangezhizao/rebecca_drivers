#!/usr/bin/env bash
# Idempotent bootstrap for the rebecca_drivers Cloud Agent environment.
#
# Runs on Cursor's default Ubuntu base image (which already ships gcc, make,
# git, curl, python3 and passwordless sudo) after the source tree is checked
# out. It apt-adds only the missing toolchain, installs uv, then does a fast
# source-derived verification build of the device-tree overlays and the
# userspace ambient daemon.
#
# It deliberately does NOT clone/build the ~2 GB Raspberry Pi kernel tree; run
# scripts/setup-rpi-kernel.sh on demand to cross-compile the .ko modules.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

echo "==> Installing toolchain packages (idempotent)"
# device-tree-compiler: build .dtbo overlays; gcc-aarch64-linux-gnu: cross-compile
# kernel modules; bc/bison/flex/libssl-dev: kernel build; libi2c-dev: userspace I2C;
# kmod: modinfo. build-essential/make/git/curl/python3-pip: usually preinstalled.
sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends \
    device-tree-compiler \
    gcc-aarch64-linux-gnu \
    bc bison flex libssl-dev \
    libi2c-dev \
    kmod \
    build-essential make git curl python3-pip

if ! command -v uv >/dev/null 2>&1; then
    echo "==> Installing uv (drives the repo's uv.lock Python project)"
    sudo pip3 install --break-system-packages -q uv
fi

echo "==> Syncing Python (uv) project: drivers/touchscreen/pytest"
uv sync --project drivers/touchscreen/pytest

echo "==> Building device-tree overlays (.dtbo)"
build_overlay() {
    local dir="$1" name="$2"
    ( cd "$dir" && dtc -@ -I dts -O dtb -o "${name}.dtbo" "${name}-overlay.dts" )
    echo "    built ${dir}/${name}.dtbo"
}
build_overlay drivers/disp_panel  panel-visionox-rm692c9
build_overlay drivers/touchscreen touch-lge-sw42000
build_overlay drivers/imu         inv-mpu6500
build_overlay drivers/power       max17040-battery

echo "==> Building userspace ambient daemon (services/ambient)"
make -C services/ambient

echo "==> install.sh complete"

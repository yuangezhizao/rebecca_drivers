#!/usr/bin/env bash
# On-demand setup of a Raspberry Pi kernel tree for cross-compiling the
# out-of-tree kernel modules in this repository (BCM2712 / CM5, aarch64).
#
# The kernel tree is large (~2 GB) and slow to prepare, so it is intentionally
# kept OUT of the Cloud Agent image and install step. Run this script once when
# you need to build the .ko modules, then build a driver, e.g.:
#
#     ./scripts/setup-rpi-kernel.sh
#     source drivers/cross_compile_export.sh "$KDIR"
#     make -C drivers/touchscreen            # produces sw42000_touchscreen.ko
#
# Environment overrides:
#   KDIR       target kernel source dir       (default: $HOME/rpi-linux)
#   RPI_BRANCH raspberrypi/linux branch/tag    (default: rpi-6.12.y)
#   KDEFCONFIG kernel defconfig                (default: bcm2712_defconfig)
set -euo pipefail

KDIR="${KDIR:-$HOME/rpi-linux}"
RPI_BRANCH="${RPI_BRANCH:-rpi-6.12.y}"
KDEFCONFIG="${KDEFCONFIG:-bcm2712_defconfig}"

export KERNEL="${KERNEL:-kernel_2712}"
export ARCH="${ARCH:-arm64}"
export CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"

if ! command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1; then
    echo "error: ${CROSS_COMPILE}gcc not found; install gcc-aarch64-linux-gnu" >&2
    exit 1
fi

if [ ! -f "$KDIR/Makefile" ]; then
    echo "==> Cloning raspberrypi/linux ($RPI_BRANCH, shallow) into $KDIR"
    git clone --depth=1 --single-branch --branch "$RPI_BRANCH" \
        https://github.com/raspberrypi/linux.git "$KDIR"
else
    echo "==> Reusing existing kernel tree at $KDIR"
fi

echo "==> Configuring kernel ($KDEFCONFIG) and preparing module build scripts"
make -C "$KDIR" "$KDEFCONFIG"
make -C "$KDIR" -j"$(nproc)" modules_prepare

echo
echo "==> Kernel tree ready for out-of-tree module builds."
echo "    KDIR=$KDIR"
echo "    Build a module with, e.g.:"
echo "      make -C drivers/touchscreen KERNEL_DIR=$KDIR"
echo "      make -C drivers/disp_panel  KDIR=$KDIR"

#!/usr/bin/env bash
# Idempotent repository bootstrap for the rebecca_drivers Cloud Agent environment.
#
# Runs after the source tree is checked out. Keeps to fast, source-derived work:
# it syncs the Python (uv) project and does a quick verification build of the
# device-tree overlays and the userspace ambient daemon. It deliberately does
# NOT clone or build the Raspberry Pi kernel tree (that is heavy and on-demand);
# use scripts/setup-rpi-kernel.sh + `make` in each driver dir to build the .ko.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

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

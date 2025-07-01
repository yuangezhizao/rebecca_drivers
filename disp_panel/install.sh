#!/bin/bash

MODULE_DRIVER_NAME="panel-visionox-rm692c9"

echo "开始安装 ${MODULE_DRIVER_NAME} 驱动喵"

# 检查是否在正确的目录
if [ ! -f "$MODULE_DRIVER_NAME.ko" ]; then
    echo "哎呀，找不到 $MODULE_DRIVER_NAME.ko 文件喵，请确保在正确的目录中运行此脚本喵"
    exit 1
fi

# # 复制内核模块
# echo "复制内核模块到 /lib/modules/$(uname -r)/kernel/drivers/gpu/drm/panel/ ..."
# sudo cp $PANEL_DRIVER_NAME.ko /lib/modules/$(uname -r)/kernel/drivers/gpu/drm/panel/

# 复制设备树 overlay
echo "复制设备树 overlay 到 /boot/firmware/overlays/ ..."
sudo cp $MODULE_DRIVER_NAME.dtbo /boot/firmware/overlays/

# 配置 /boot/firmware/config.txt
echo "配置 /boot/firmware/config.txt ..."
if ! grep -q "dtoverlay=$MODULE_DRIVER_NAME" /boot/firmware/config.txt; then
    echo "dtoverlay=$MODULE_DRIVER_NAME" | sudo tee -a /boot/firmware/config.txt
    echo "已添加 overlay 配置到 /boot/firmware/config.txt 喵"
else
    echo "overlay 配置已经存在喵"
fi

echo "安装完成了喵，请重启系统以应用更改喵~" 
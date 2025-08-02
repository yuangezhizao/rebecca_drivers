#!/bin/bash

MODULE_DRIVER_NAME="opt3001"

echo "开始卸载 ${MODULE_DRIVER_NAME} 驱动喵"

# 停止自动背光控制
echo "停止自动背光控制..."
if [ -f "/sys/bus/iio/devices/iio:device0/backlight_control/backlight_enabled" ]; then
    echo 0 | sudo tee /sys/bus/iio/devices/iio:device0/backlight_control/backlight_enabled > /dev/null 2>&1
fi

# 卸载模块
echo "卸载驱动模块..."
sudo modprobe -r $MODULE_DRIVER_NAME 2>/dev/null || true

# 删除设备树 overlay
echo "删除设备树 overlay ..."
sudo rm -f /boot/firmware/overlays/$MODULE_DRIVER_NAME.dtbo

# 从 /boot/firmware/config.txt 中移除 overlay 配置
echo "从 /boot/firmware/config.txt 中移除 overlay 配置 ..."
sudo sed -i "/dtoverlay=$MODULE_DRIVER_NAME/d" /boot/firmware/config.txt

# 删除模块文件
echo "删除模块文件..."
sudo rm -f /lib/modules/$(uname -r)/extra/$MODULE_DRIVER_NAME.ko
sudo depmod -a

# 删除测试脚本
echo "删除测试脚本..."
rm -f test_opt3001.sh config_opt3001.sh

echo "卸载完成了喵，请重启系统以应用更改喵~"
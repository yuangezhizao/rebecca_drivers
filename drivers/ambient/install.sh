#!/bin/bash

MODULE_DRIVER_NAME="opt3001"

echo "开始安装 ${MODULE_DRIVER_NAME} 光照传感器驱动喵"

# 检查是否在正确的目录
if [ ! -f "$MODULE_DRIVER_NAME.ko" ]; then
    echo "哎呀，找不到 $MODULE_DRIVER_NAME.ko 文件喵，请确保在正确的目录中运行此脚本喵"
    exit 1
fi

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

# 启用 I2C
echo "启用 I2C 接口..."
if ! grep -q "dtparam=i2c_arm=on" /boot/firmware/config.txt; then
    echo "dtparam=i2c_arm=on" | sudo tee -a /boot/firmware/config.txt
    echo "已启用 I2C 接口喵"
else
    echo "I2C 接口已经启用喵"
fi

# 安装驱动模块
echo "安装驱动模块..."
sudo make -C /lib/modules/$(uname -r)/build M=$(pwd) modules_install
sudo depmod -a

# 创建测试脚本
echo "创建测试脚本..."
cat > test_opt3001.sh << 'EOF'
#!/bin/bash

echo "=== OPT3001 光照传感器测试 ==="

# 检查设备是否存在
DEVICE_PATH="/sys/bus/iio/devices"
OPT3001_DEVICE=""

for device in $DEVICE_PATH/iio:device*; do
    if [ -f "$device/name" ] && [ "$(cat $device/name)" = "opt3001" ]; then
        OPT3001_DEVICE="$device"
        break
    fi
done

if [ -z "$OPT3001_DEVICE" ]; then
    echo "错误: 找不到 OPT3001 设备，请检查驱动是否正确加载"
    exit 1
fi

echo "找到设备: $OPT3001_DEVICE"

# 读取光照值
echo "当前光照值:"
if [ -f "$OPT3001_DEVICE/in_illuminance_input" ]; then
    LUX=$(cat $OPT3001_DEVICE/in_illuminance_input)
    echo "  光照强度: $LUX lux"
else
    echo "  无法读取光照值"
fi

# 检查背光控制状态
echo "背光控制状态:"
if [ -f "$OPT3001_DEVICE/backlight_control/backlight_enabled" ]; then
    ENABLED=$(cat $OPT3001_DEVICE/backlight_control/backlight_enabled)
    MIN_LUX=$(cat $OPT3001_DEVICE/backlight_control/min_lux)
    MAX_LUX=$(cat $OPT3001_DEVICE/backlight_control/max_lux)
    
    echo "  自动背光控制: $([ "$ENABLED" = "1" ] && echo "启用" || echo "禁用")"
    echo "  最小 lux 值: $MIN_LUX"
    echo "  最大 lux 值: $MAX_LUX"
else
    echo "  背光控制功能不可用"
fi

# 检查当前屏幕亮度
echo "当前屏幕亮度:"
if [ -f "/sys/class/backlight/1f00130000.dsi.0/brightness" ]; then
    BRIGHTNESS=$(cat /sys/class/backlight/1f00130000.dsi.0/brightness)
    MAX_BRIGHT=$(cat /sys/class/backlight/1f00130000.dsi.0/max_brightness)
    echo "  亮度值: $BRIGHTNESS / $MAX_BRIGHT"
else
    echo "  无法读取屏幕亮度"
fi

echo "测试完成！"
EOF

chmod +x test_opt3001.sh

# 创建配置脚本
echo "创建配置脚本..."
cat > config_opt3001.sh << 'EOF'
#!/bin/bash

DEVICE_PATH="/sys/bus/iio/devices"
OPT3001_DEVICE=""

# 查找设备
for device in $DEVICE_PATH/iio:device*; do
    if [ -f "$device/name" ] && [ "$(cat $device/name)" = "opt3001" ]; then
        OPT3001_DEVICE="$device"
        break
    fi
done

if [ -z "$OPT3001_DEVICE" ]; then
    echo "错误: 找不到 OPT3001 设备"
    exit 1
fi

case "$1" in
    enable)
        echo 1 | sudo tee $OPT3001_DEVICE/backlight_control/backlight_enabled > /dev/null
        echo "自动背光控制已启用"
        ;;
    disable)
        echo 0 | sudo tee $OPT3001_DEVICE/backlight_control/backlight_enabled > /dev/null
        echo "自动背光控制已禁用"
        ;;
    set-range)
        if [ -z "$2" ] || [ -z "$3" ]; then
            echo "用法: $0 set-range <min_lux> <max_lux>"
            exit 1
        fi
        echo $2 | sudo tee $OPT3001_DEVICE/backlight_control/min_lux > /dev/null
        echo $3 | sudo tee $OPT3001_DEVICE/backlight_control/max_lux > /dev/null
        echo "Lux 范围设置为: $2 - $3"
        ;;
    status)
        ./test_opt3001.sh
        ;;
    *)
        echo "用法: $0 {enable|disable|set-range <min> <max>|status}"
        echo "  enable       - 启用自动背光控制"
        echo "  disable      - 禁用自动背光控制"
        echo "  set-range    - 设置 lux 范围"
        echo "  status       - 显示状态"
        exit 1
        ;;
esac
EOF

chmod +x config_opt3001.sh

echo ""
echo "安装完成了喵！"
echo ""
echo "使用说明:"
echo "1. 重启系统以加载驱动: sudo reboot"
echo "2. 测试传感器功能: ./test_opt3001.sh"
echo "3. 配置自动背光: ./config_opt3001.sh {enable|disable|set-range|status}"
echo ""
echo "示例配置命令:"
echo "  启用自动背光: ./config_opt3001.sh enable"
echo "  设置 lux 范围: ./config_opt3001.sh set-range 10 500"
echo "  查看状态: ./config_opt3001.sh status"
echo ""
echo "注意: 请确保 OPT3001 传感器正确连接到 I2C1 总线 (GPIO 2/3)"
echo "默认 I2C 地址为 0x44"
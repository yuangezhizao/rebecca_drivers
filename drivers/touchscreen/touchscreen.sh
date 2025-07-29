#!/bin/bash

# SW42000 触摸屏鼠标指针控制脚本
# 当触摸时隐藏鼠标指针，离开时显示

DEVICE_NAME="SW42000 Multi-Touch Touchscreen"
LOG_FILE="/var/log/sw42000_cursor.log"

# 日志函数
log_message() {
    echo "$(date '+%Y-%m-%d %H:%M:%S') - $1" >> "$LOG_FILE"
}

# 查找触摸设备
find_touch_device() {
    for device in /dev/input/event*; do
        if [ -e "$device" ]; then
            device_name=$(cat "/sys/class/input/$(basename $device)/device/name" 2>/dev/null)
            if [[ "$device_name" == *"SW42000"* ]]; then
                echo "$device"
                return 0
            fi
        fi
    done
    return 1
}

# 隐藏鼠标指针
hide_cursor() {
    # 使用 unclutter 隐藏鼠标指针
    killall unclutter 2>/dev/null
    unclutter -idle 0 -root &
    log_message "Mouse cursor hidden"
}

# 显示鼠标指针
show_cursor() {
    killall unclutter 2>/dev/null
    log_message "Mouse cursor shown"
}

# 监控触摸事件
monitor_touch() {
    local device=$1
    local touch_active=false
    
    log_message "Starting touch monitoring on $device"
    
    evtest "$device" | while read line; do
        if [[ $line == *"BTN_TOOL_FINGER"* ]]; then
            if [[ $line == *"value 1"* ]] && [ "$touch_active" = false ]; then
                # 开始触摸
                hide_cursor
                touch_active=true
            elif [[ $line == *"value 0"* ]] && [ "$touch_active" = true ]; then
                # 结束触摸
                show_cursor
                touch_active=false
            fi
        fi
    done
}

# 主函数
main() {
    log_message "SW42000 cursor control script started"
    
    # 检查必要工具
    if ! command -v evtest &> /dev/null; then
        echo "Error: evtest not found. Please install: sudo apt install evtest"
        log_message "Error: evtest not found"
        exit 1
    fi
    
    if ! command -v unclutter &> /dev/null; then
        echo "Error: unclutter not found. Please install: sudo apt install unclutter"
        log_message "Error: unclutter not found"
        exit 1
    fi
    
    # 查找触摸设备
    touch_device=$(find_touch_device)
    if [ $? -ne 0 ] || [ -z "$touch_device" ]; then
        echo "Error: SW42000 touchscreen device not found"
        log_message "Error: Touchscreen device not found"
        exit 1
    fi
    
    echo "Found touchscreen device: $touch_device"
    log_message "Found touchscreen device: $touch_device"
    
    # 开始监控
    monitor_touch "$touch_device"
}

# 信号处理
trap 'show_cursor; log_message "Script terminated"; exit 0' SIGINT SIGTERM

# 如果直接运行脚本
if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
    main "$@"
fi
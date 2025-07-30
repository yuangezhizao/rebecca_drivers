#!/bin/bash

# 设置默认语言为中文
LANG=${LANG:-"zh_CN"}

# 埋伏一手，防止有人环境是英格力士（因为我的就是）
function msg() 
{
    if [[ "$LANG" == "zh_CN" ]]; then
        echo "$1"
    else
        echo "$2"
    fi
}

# 检查是否传入了KDIR参数
if [ -z "$1" ]; then
    msg "错误: 请提供KDIR路径作为参数喵" "Error: Please provide KDIR path as argument meow"
    msg "用法: . $0 <KDIR路径>" "Usage: . $0 <KDIR path>"
    msg "示例: . $0 /home/user/rpi-linux" "Example: . $0 /home/user/rpi-linux"
    return 1 2>/dev/null || exit 1
fi

# 检查路径是否存在
if [ ! -d "$1" ]; then
    msg "错误: 指定的内核目录不存在喵" "Error: Specified kernel directory doesn't exist meow"
    msg "请检查路径是否正确喵" "Please check if the path is correct meow"
    return 1 2>/dev/null || exit 1
fi

# 检查是否为有效的内核源码目录
if [ ! -f "$1/Makefile" ] || [ ! -d "$1/include" ]; then
    msg "警告: 指定的目录可能不是有效的内核源码目录喵" "Warning: The directory may not be a valid kernel source directory meow"
fi

# 自动检测交叉编译工具
DETECT_CROSS=$(which aarch64-linux-gnu-gcc 2>/dev/null)
if [ -z "$DETECT_CROSS" ]; then
    msg "警告: 未找到aarch64-linux-gnu-gcc，请确保已安装交叉编译工具喵" "Warning: aarch64-linux-gnu-gcc not found, ensure cross-compile tools are installed meow"
fi

export KERNEL=kernel_2712
export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export KDIR="$1"

msg "环境变量已设置:" "Environment variables set:"
echo "KERNEL=$KERNEL"
echo "ARCH=$ARCH" 
echo "CROSS_COMPILE=$CROSS_COMPILE"
echo "KDIR=$KDIR"

# 递归为所有install.sh和uninstall.sh文件添加可执行权限
SCRIPT_DIR="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")"
PARENT_DIR="$(dirname "$SCRIPT_DIR")"

# 查找并添加执行权限
msg "正在为安装脚本添加执行权限..." "Adding execute permissions to installation scripts..."
find "$PARENT_DIR" -name "install.sh" -o -name "uninstall.sh" | while read -r script; do
    chmod +x "$script"
    msg "已添加执行权限: $script" "Added execute permission: $script"
done

msg "所有脚本已添加执行权限!" "All scripts now have execute permissions!"
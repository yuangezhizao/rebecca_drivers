#!/bin/bash

# 检查是否传入了KDIR参数
if [ -z "$1" ]; then
    echo "错误: 请提供KDIR路径作为参数"
    echo "用法: . $0 <KDIR路径>"
    echo "示例: . $0 /home/user/rpi-linux"
    exit 1
fi

export KERNEL=kernel_2712
export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export KDIR="$1"

echo "环境变量已设置:"
echo "KERNEL=$KERNEL"
echo "ARCH=$ARCH" 
echo "CROSS_COMPILE=$CROSS_COMPILE"
echo "KDIR=$KDIR"

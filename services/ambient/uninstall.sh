#!/bin/bash

# 检查是否以root权限运行
if [ "$EUID" -ne 0 ]; then 
    echo "请使用sudo运行此脚本"
    exit 1
fi

echo "=== 卸载OPT3001亮度控制服务 ==="

# 1. 停止服务
echo "停止服务..."
systemctl stop opt3001-brightness.service

# 2. 禁用服务
echo "禁用服务..."
systemctl disable opt3001-brightness.service

# 3. 删除服务文件
echo "删除服务文件..."
rm -f /etc/systemd/system/opt3001-brightness.service

# 4. 删除脚本
echo "删除脚本文件..."
rm -f /usr/local/bin/opt3001-daemon.py

# 5. 重新加载systemd
echo "重新加载systemd配置..."
systemctl daemon-reload

echo ""
echo "卸载完成！"
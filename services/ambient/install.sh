#!/bin/bash

# 检查是否以root权限运行
if [ "$EUID" -ne 0 ]; then 
    echo "请使用sudo运行此脚本"
    exit 1
fi

echo "=== 安装OPT3001亮度控制服务 ==="

# 1. 安装Python依赖
echo "安装Python依赖..."
# pip3 install smbus2

# 2. 复制守护进程脚本
echo "复制守护进程脚本..."
cp opt3001-daemon.py /usr/local/bin/
chmod +x /usr/local/bin/opt3001-daemon.py

# 3. 复制systemd服务文件
echo "安装systemd服务..."
cp opt3001-brightness.service /etc/systemd/system/

# 4. 启用I2C
echo "启用I2C接口..."
if ! grep -q "^i2c-dev" /etc/modules; then
    echo "i2c-dev" >> /etc/modules
fi

if ! grep -q "^dtparam=i2c_arm=on" /boot/firmware/config.txt; then
    echo "dtparam=i2c_arm=on" >> /boot/firmware/config.txt
fi

# 5. 重新加载systemd
echo "重新加载systemd配置..."
systemctl daemon-reload

# 6. 启用服务（开机自启）
echo "启用服务..."
systemctl enable opt3001-brightness.service

# 7. 启动服务
echo "启动服务..."
systemctl start opt3001-brightness.service

# 8. 检查服务状态
echo ""
echo "=== 服务状态 ==="
systemctl status opt3001-brightness.service --no-pager

echo ""
echo "安装完成！"
echo ""
echo "有用的命令："
echo "  查看服务状态: sudo systemctl status opt3001-brightness"
echo "  查看服务日志: sudo journalctl -u opt3001-brightness -f"
echo "  停止服务: sudo systemctl stop opt3001-brightness"
echo "  禁用服务: sudo systemctl disable opt3001-brightness"
echo "  重启服务: sudo systemctl restart opt3001-brightness"
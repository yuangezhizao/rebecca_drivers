#!/bin/bash

# 检查是否以root权限运行
if [ "$EUID" -ne 0 ]; then 
    echo "请使用sudo运行此脚本"
    exit 1
fi

# 颜色定义
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

echo "=== 卸载OPT3001亮度控制服务 ==="
echo ""

# 1. 检查服务是否存在
if systemctl list-unit-files | grep -q opt3001-brightness.service; then
    echo "找到已安装的服务"
    
    # 检查服务是否正在运行
    if systemctl is-active --quiet opt3001-brightness.service; then
        echo "停止服务..."
        systemctl stop opt3001-brightness.service
    fi
    
    # 2. 禁用服务
    if systemctl is-enabled --quiet opt3001-brightness.service; then
        echo "禁用服务..."
        systemctl disable opt3001-brightness.service
    fi
    
    # 3. 删除服务文件
    echo "删除服务文件..."
    rm -f /etc/systemd/system/opt3001-brightness.service
else
    echo -e "${YELLOW}未找到已安装的服务${NC}"
fi

# 4. 检测并删除相应的可执行文件
echo ""
echo "检查已安装的版本..."

REMOVED_COUNT=0

# 检查Python版本
if [ -f /usr/local/bin/opt3001-daemon.py ]; then
    echo "找到Python版本"
    rm -f /usr/local/bin/opt3001-daemon.py
    echo -e "${GREEN}已删除Python版本${NC}"
    ((REMOVED_COUNT++))
fi

# 检查C语言版本
if [ -f /usr/local/bin/opt3001-daemon ]; then
    echo "找到C语言版本"
    rm -f /usr/local/bin/opt3001-daemon
    echo -e "${GREEN}已删除C语言版本${NC}"
    ((REMOVED_COUNT++))
fi

if [ $REMOVED_COUNT -eq 0 ]; then
    echo -e "${YELLOW}未找到已安装的可执行文件${NC}"
fi

# 5. 重新加载systemd
echo ""
echo "重新加载systemd配置..."
systemctl daemon-reload

# 6. 询问是否保留I2C配置
echo ""
read -p "是否保留I2C配置? (y/n): " keep_i2c
if [[ ! $keep_i2c =~ ^[Yy]$ ]]; then
    echo "清理I2C配置..."
    # 从/etc/modules中删除i2c-dev
    if grep -q "^i2c-dev" /etc/modules; then
        sed -i '/^i2c-dev/d' /etc/modules
        echo "已从/etc/modules中删除i2c-dev"
    fi
    
    # 注意：不自动修改config.txt，因为可能有其他程序需要I2C
    echo -e "${YELLOW}提示：/boot/firmware/config.txt中的I2C设置未被修改${NC}"
    echo -e "${YELLOW}如需完全禁用I2C，请手动编辑该文件${NC}"
fi

echo ""
echo -e "${GREEN}卸载完成！${NC}"

# 显示清理结果
echo ""
echo "清理摘要："
echo "  - 已停止并禁用systemd服务"
echo "  - 已删除服务配置文件"
if [ $REMOVED_COUNT -gt 0 ]; then
    echo "  - 已删除 $REMOVED_COUNT 个可执行文件"
fi
if [[ ! $keep_i2c =~ ^[Yy]$ ]]; then
    echo "  - 已清理I2C模块配置"
fi
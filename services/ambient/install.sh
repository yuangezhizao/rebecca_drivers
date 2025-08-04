#!/bin/bash
# filepath: /home/icingtomato/Documents/rebecca_drivers/services/ambient/install.sh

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

echo "=== 安装OPT3001亮度控制服务 ==="
echo ""

# 选择版本
echo "请选择要安装的版本："
echo "1) Python版本 (简单，依赖Python环境)"
echo "2) C语言版本 (高效，需要编译)"
echo ""
read -p "请输入选择 (1-2): " choice

case $choice in
    1)
        VERSION="python"
        echo -e "${GREEN}选择了Python版本${NC}"
        ;;
    2)
        VERSION="c"
        echo -e "${GREEN}选择了C语言版本${NC}"
        ;;
    *)
        echo -e "${RED}无效选择！${NC}"
        exit 1
        ;;
esac

echo ""

# 公共部分：启用I2C
echo "启用I2C接口..."
if ! grep -q "^i2c-dev" /etc/modules; then
    echo "i2c-dev" >> /etc/modules
fi

if ! grep -q "^dtparam=i2c_arm=on" /boot/firmware/config.txt; then
    echo "dtparam=i2c_arm=on" >> /boot/firmware/config.txt
fi

# 加载i2c-dev模块
modprobe i2c-dev 2>/dev/null

# 检查I2C设备
echo "检查I2C设备..."
if command -v i2cdetect >/dev/null 2>&1; then
    echo "扫描I2C总线1上的设备："
    i2cdetect -y 1
else
    echo -e "${YELLOW}未安装i2c-tools，跳过I2C设备检查${NC}"
fi

if [ "$VERSION" = "python" ]; then
    # Python版本安装
    echo ""
    echo "=== 安装Python版本 ==="
    
    # 1. 检查Python3
    if ! command -v python3 >/dev/null 2>&1; then
        echo -e "${RED}错误：未找到Python3${NC}"
        exit 1
    fi
    
    # 2. 安装Python依赖
    echo "安装Python依赖..."
    if command -v pip3 >/dev/null 2>&1; then
        # pip3 install smbus2
        echo "安装smbus2模块..."
    else
        echo -e "${YELLOW}警告：未找到pip3，请手动安装smbus2模块${NC}"
        echo "可以使用: apt-get install python3-smbus"
    fi
    
    # 3. 复制Python脚本
    echo "复制守护进程脚本..."
    if [ ! -f "opt3001-daemon.py" ]; then
        echo -e "${RED}错误：未找到opt3001-daemon.py文件${NC}"
        exit 1
    fi
    cp opt3001-daemon.py /usr/local/bin/
    chmod +x /usr/local/bin/opt3001-daemon.py
    
    # 4. 创建systemd服务文件
    echo "创建systemd服务文件..."
    cat > /etc/systemd/system/opt3001-brightness.service << EOF
[Unit]
Description=OPT3001 Automatic Brightness Control (Python)
After=multi-user.target
Wants=graphical.target

[Service]
Type=simple
ExecStart=/usr/bin/python3 /usr/local/bin/opt3001-daemon.py --quiet
Restart=always
RestartSec=10
User=root

Environment="PYTHONUNBUFFERED=1"
StandardOutput=journal
StandardError=journal

Nice=-10
IOSchedulingClass=realtime
IOSchedulingPriority=0

[Install]
WantedBy=multi-user.target
EOF

else
    # C语言版本安装
    echo ""
    echo "=== 安装C语言版本 ==="
    
    # 1. 检查编译器
    if ! command -v gcc >/dev/null 2>&1; then
        echo -e "${RED}错误：未找到gcc编译器${NC}"
        echo "请先安装: apt-get install build-essential"
        exit 1
    fi
    
    # 2. 编译C程序
    echo "编译C程序..."
    if [ ! -f "opt3001-daemon.c" ]; then
        echo -e "${RED}错误：未找到opt3001-daemon.c文件${NC}"
        exit 1
    fi
    
    gcc -Wall -O2 -pthread opt3001-daemon.c -o opt3001-daemon -lm -lpthread
    if [ $? -ne 0 ]; then
        echo -e "${RED}编译失败！${NC}"
        exit 1
    fi
    echo -e "${GREEN}编译成功${NC}"
    
    # 3. 安装二进制文件
    echo "安装二进制文件..."
    cp opt3001-daemon /usr/local/bin/
    chmod +x /usr/local/bin/opt3001-daemon
    
    # 4. 创建systemd服务文件
    echo "创建systemd服务文件..."
    cat > /etc/systemd/system/opt3001-brightness.service << EOF
[Unit]
Description=OPT3001 Automatic Brightness Control (C)
After=multi-user.target
Wants=graphical.target

[Service]
Type=simple
ExecStart=/usr/local/bin/opt3001-daemon -q
Restart=always
RestartSec=10
User=root

Nice=-10
IOSchedulingClass=realtime
IOSchedulingPriority=0

[Install]
WantedBy=multi-user.target
EOF

fi

# 5. 重新加载systemd
echo ""
echo "重新加载systemd配置..."
systemctl daemon-reload

# 6. 启用服务（开机自启）
echo "启用服务..."
systemctl enable opt3001-brightness.service

# 7. 询问是否立即启动
echo ""
read -p "是否立即启动服务? (y/n): " start_now
if [[ $start_now =~ ^[Yy]$ ]]; then
    echo "启动服务..."
    systemctl start opt3001-brightness.service
    
    # 等待一下让服务启动
    sleep 2
    
    # 检查服务状态
    echo ""
    echo "=== 服务状态 ==="
    systemctl status opt3001-brightness.service --no-pager
else
    echo -e "${YELLOW}服务已安装但未启动${NC}"
fi

# 显示有用信息
echo ""
echo -e "${GREEN}安装完成！${NC}"
echo ""
echo "安装信息："
if [ "$VERSION" = "python" ]; then
    echo "  版本: Python"
    echo "  可执行文件: /usr/local/bin/opt3001-daemon.py"
else
    echo "  版本: C语言"
    echo "  可执行文件: /usr/local/bin/opt3001-daemon"
fi
echo "  服务文件: /etc/systemd/system/opt3001-brightness.service"
echo ""
echo "有用的命令："
echo "  查看服务状态: sudo systemctl status opt3001-brightness"
echo "  查看服务日志: sudo journalctl -u opt3001-brightness -f"
echo "  启动服务: sudo systemctl start opt3001-brightness"
echo "  停止服务: sudo systemctl stop opt3001-brightness"
echo "  重启服务: sudo systemctl restart opt3001-brightness"
echo "  禁用服务: sudo systemctl disable opt3001-brightness"
echo ""

# 检查是否需要重启
if ! lsmod | grep -q i2c_dev; then
    echo -e "${YELLOW}提示：I2C模块尚未加载，可能需要重启系统${NC}"
fi
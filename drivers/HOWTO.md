# 我应该如何编译？

## 针对网络不好的用户

你需要换 APT 源

```bash
sudo sed -i 's/deb.debian.org/mirrors.ustc.edu.cn/g' /etc/apt/sources.list

sudo sed \
  -e 's|http://archive.raspberrypi.org|http://mirrors.ustc.edu.cn/raspberrypi|g' \
  -e 's|http://archive.raspberrypi.com|http://mirrors.ustc.edu.cn/raspberrypi|g' \
  -i.bak \
  /etc/apt/sources.list.d/raspi.list

sudo apt update
sudo apt upgrade
```

## 配置<s>原神！</s>原生编译环境

```bash
sudo apt install git
sudo apt install bc bison flex libssl-dev make
sudo apt install linux-headers-rpi-v8
```

## 克隆 Linux 内核源码

```bash
git clone --depth=1 https://github.com/raspberrypi/linux
```

## 简单设置

`sudo crontab -e` 添加以下内容：

```bash
@reboot sleep 20 && /home/icingtomato/touchscreen.sh &
@reboot sleep 20 && echo 500 | sudo tee /sys/class/backlight/1f00130000.dsi.0/brightness
```

把 `panel-visionox-rm692c9.ko` 复制到 `/lib/modules/6.12.25+rpt-rpi-2712/updates/` 目录下。

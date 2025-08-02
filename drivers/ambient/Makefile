MODULE_DRIVER_NAME = opt3001

obj-m := $(MODULE_DRIVER_NAME).o

# 内核目录
KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

# 编译目标
default: all

all: module dtbo

module:
	@echo "编译 $(MODULE_DRIVER_NAME) 驱动模块..."
	$(MAKE) -C $(KDIR) M=$(PWD) modules

dtbo:
	@echo "编译设备树覆盖层..."
	dtc -@ -I dts -O dtb -o $(MODULE_DRIVER_NAME).dtbo $(MODULE_DRIVER_NAME)-overlay.dts

clean:
	@echo "清理编译文件..."
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f $(MODULE_DRIVER_NAME).dtbo
	rm -f *.ko *.o *.mod.c *.mod.o *.symvers *.order .*.cmd
	rm -rf .tmp_versions

# 安装目标
install: all
	@echo "安装 $(MODULE_DRIVER_NAME) 驱动..."
	sudo $(MAKE) -C $(KDIR) M=$(PWD) modules_install
	sudo depmod -a
	sudo cp $(MODULE_DRIVER_NAME).dtbo /boot/firmware/overlays/
	@echo "驱动安装完成，请重启系统后生效"

# 卸载目标
uninstall:
	@echo "卸载 $(MODULE_DRIVER_NAME) 驱动..."
	sudo rm -f /lib/modules/$(shell uname -r)/extra/$(MODULE_DRIVER_NAME).ko
	sudo rm -f /boot/firmware/overlays/$(MODULE_DRIVER_NAME).dtbo
	sudo depmod -a
	@echo "驱动卸载完成"

# 加载模块
load:
	@echo "加载 $(MODULE_DRIVER_NAME) 驱动模块..."
	sudo modprobe $(MODULE_DRIVER_NAME)

# 卸载模块
unload:
	@echo "卸载 $(MODULE_DRIVER_NAME) 驱动模块..."
	sudo modprobe -r $(MODULE_DRIVER_NAME)

# 显示模块信息
info:
	@echo "$(MODULE_DRIVER_NAME) 驱动信息:"
	modinfo $(MODULE_DRIVER_NAME).ko 2>/dev/null || echo "模块尚未编译"

# 测试传感器
test:
	@echo "测试 OPT3001 传感器..."
	@if [ -d /sys/bus/iio/devices/iio:device0 ]; then \
		echo "光照值: $$(cat /sys/bus/iio/devices/iio:device0/in_illuminance_input) lux"; \
		echo "自动背光控制状态: $$(cat /sys/bus/iio/devices/iio:device0/backlight_control/backlight_enabled)"; \
		echo "最小 lux 值: $$(cat /sys/bus/iio/devices/iio:device0/backlight_control/min_lux)"; \
		echo "最大 lux 值: $$(cat /sys/bus/iio/devices/iio:device0/backlight_control/max_lux)"; \
	else \
		echo "传感器设备未找到，请检查驱动是否正确加载"; \
	fi

# 启用自动背光控制
enable-backlight:
	@echo "启用自动背光控制..."
	@echo 1 | sudo tee /sys/bus/iio/devices/iio:device0/backlight_control/backlight_enabled > /dev/null
	@echo "自动背光控制已启用"

# 禁用自动背光控制
disable-backlight:
	@echo "禁用自动背光控制..."
	@echo 0 | sudo tee /sys/bus/iio/devices/iio:device0/backlight_control/backlight_enabled > /dev/null
	@echo "自动背光控制已禁用"

# 帮助信息
help:
	@echo "可用的 make 目标:"
	@echo "  all              - 编译驱动模块和设备树"
	@echo "  module           - 只编译驱动模块"
	@echo "  dtbo             - 只编译设备树覆盖层"
	@echo "  clean            - 清理编译文件"
	@echo "  install          - 安装驱动到系统"
	@echo "  uninstall        - 从系统卸载驱动"
	@echo "  load             - 加载驱动模块"
	@echo "  unload           - 卸载驱动模块"
	@echo "  info             - 显示模块信息"
	@echo "  test             - 测试传感器功能"
	@echo "  enable-backlight - 启用自动背光控制"
	@echo "  disable-backlight- 禁用自动背光控制"
	@echo "  help             - 显示此帮助信息"

.PHONY: all module dtbo clean install uninstall load unload info test enable-backlight disable-backlight help
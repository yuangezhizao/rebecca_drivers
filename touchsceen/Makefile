# 触摸屏驱动 Makefile
# 支持SW42000芯片的触摸屏驱动模块

# 模块名称
MODULE_NAME := touchscreen-lge-sw42000

# 内核目录
KDIR := /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

# 模块对象
obj-m := $(MODULE_NAME).o

# 源文件列表
$(MODULE_NAME)-objs := touch_core.o \
                       touch_core_sysfs.o \
                       touch_common.o \
                       touch_i2c.o \
                       touch_spi.o \
                       touch_model.o \
                       touch_notify.o \
                       sw42000/touch_sw42000.o \
                       sw42000/touch_sw42000_abt.o \
                       sw42000/touch_sw42000_prd.o

# 编译标志
ccflags-y += -I$(PWD)/include
ccflags-y += -I$(PWD)/sw42000
ccflags-y += -DCONFIG_LGE_TOUCH_CORE=1
ccflags-y += -DCONFIG_LGE_TOUCH_SW42000=1

# 调试选项（可选）
ifdef DEBUG
    ccflags-y += -DDEBUG -g
endif

# 默认目标
default: all

all:
	@echo "正在编译触摸屏驱动模块..."
	$(MAKE) -C $(KDIR) M=$(PWD) modules

# 清理目标
clean:
	@echo "清理编译文件..."
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f *.o *.ko *.mod.c *.mod.o *.symvers *.order
	rm -f sw42000/*.o

# 安装模块
install: all
	@echo "安装驱动模块..."
	sudo $(MAKE) -C $(KDIR) M=$(PWD) modules_install
	sudo depmod -a
	@echo "驱动模块安装完成"

# 卸载模块
uninstall:
	@echo "卸载驱动模块..."
	sudo modprobe -r $(MODULE_NAME) || true
	sudo rm -f /lib/modules/$(shell uname -r)/extra/$(MODULE_NAME).ko
	sudo depmod -a
	@echo "驱动模块卸载完成"

# 加载模块
load: install
	@echo "加载驱动模块..."
	sudo modprobe $(MODULE_NAME)
	@echo "驱动模块加载完成"

# 移除模块
remove:
	@echo "移除驱动模块..."
	sudo modprobe -r $(MODULE_NAME)
	@echo "驱动模块移除完成"

# 查看模块信息
info:
	@echo "模块信息:"
	@modinfo $(MODULE_NAME).ko 2>/dev/null || echo "模块未编译"

# 查看模块是否已加载
status:
	@echo "检查模块状态:"
	@lsmod | grep $(MODULE_NAME) || echo "模块未加载"

# 帮助信息
help:
	@echo "可用的 make 目标:"
	@echo "  all      - 编译驱动模块"
	@echo "  clean    - 清理编译文件"
	@echo "  install  - 安装驱动模块"
	@echo "  uninstall- 卸载驱动模块"
	@echo "  load     - 加载驱动模块"
	@echo "  remove   - 移除驱动模块"
	@echo "  info     - 显示模块信息"
	@echo "  status   - 检查模块状态"
	@echo "  help     - 显示此帮助信息"
	@echo ""
	@echo "编译选项:"
	@echo "  make DEBUG=1 - 启用调试模式编译"

# 伪目标
.PHONY: all clean install uninstall load remove info status help default


# SPDX-License-Identifier: GPL-2.0
#
# Makefile for LG SW42000 Touchscreen driver
#

# Get kernel version and build directory
KERNEL_VERSION ?= $(shell uname -r)
KERNEL_DIR ?= /lib/modules/$(KERNEL_VERSION)/build
PWD := $(shell pwd)

# Module name
obj-m += sw42000_touchscreen.o

# Compilation flags
ccflags-y += -DDEBUG
ccflags-y += -Wno-unused-function
ccflags-y += -Wno-unused-variable

# Default target
all:
	@echo "Building SW42000 touchscreen driver for kernel $(KERNEL_VERSION)"
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) modules
	dtc -@ -I dts -O dtb -o touch-lge-sw42000.dtbo touch-lge-sw42000-overlay.dts

# Clean target
clean:
	@echo "Cleaning SW42000 touchscreen driver"
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) clean
	rm -f *.ko *.o *.mod.c *.mod.o *.symvers *.order .*.cmd
	rm -rf .tmp_versions

# Install target
install: all
	@echo "Installing SW42000 touchscreen driver"
	sudo $(MAKE) -C $(KERNEL_DIR) M=$(PWD) modules_install
	sudo depmod -a

# Uninstall target
uninstall:
	@echo "Uninstalling SW42000 touchscreen driver"
	sudo rm -f /lib/modules/$(KERNEL_VERSION)/extra/sw42000_touchscreen.ko
	sudo depmod -a

# Load module
load:
	@echo "Loading SW42000 touchscreen driver"
	sudo modprobe sw42000_touchscreen

# Unload module
unload:
	@echo "Unloading SW42000 touchscreen driver"
	sudo modprobe -r sw42000_touchscreen

# Show module info
info:
	@echo "SW42000 touchscreen driver information:"
	modinfo sw42000_touchscreen.ko 2>/dev/null || echo "Module not built yet"

# Help target
help:
	@echo "Available targets:"
	@echo "  all       - Build the driver module"
	@echo "  clean     - Clean build files"
	@echo "  install   - Install the driver module"
	@echo "  uninstall - Remove the driver module"
	@echo "  load      - Load the driver module"
	@echo "  unload    - Unload the driver module"
	@echo "  info      - Show module information"
	@echo "  help      - Show this help message"

.PHONY: all clean install uninstall load unload info help

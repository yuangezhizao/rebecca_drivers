MODULE_DRIVER_NAME = touch-lge-sw42000

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

default:
	dtc -@ -I dts -O dtb -o $(MODULE_DRIVER_NAME).dtbo $(MODULE_DRIVER_NAME)-overlay.dts
	
clean:
	rm -f $(MODULE_DRIVER_NAME).dtbo

install:
	./install.sh

uninstall:
	./uninstall.sh

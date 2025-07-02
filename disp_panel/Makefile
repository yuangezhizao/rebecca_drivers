MODULE_DRIVER_NAME = panel-visionox-rm692c9

obj-m := $(MODULE_DRIVER_NAME).o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

default:
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	dtc -@ -I dts -O dtb -o $(MODULE_DRIVER_NAME).dtbo $(MODULE_DRIVER_NAME)-overlay.dts
	
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f $(MODULE_DRIVER_NAME).dtbo

install:
	./install.sh

uninstall:
	./uninstall.sh

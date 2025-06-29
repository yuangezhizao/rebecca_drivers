PANEL_DRIVER_NAME = panel-visionox-rm692c9

obj-m := $(PANEL_DRIVER_NAME).o

KDIR := /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

default:
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	dtc -@ -I dts -O dtb -o $(PANEL_DRIVER_NAME).dtbo $(PANEL_DRIVER_NAME)-overlay.dts
	
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f $(PANEL_DRIVER_NAME).dtbo

install:
	./install.sh

uninstall:
	./uninstall.sh

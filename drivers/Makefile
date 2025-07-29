.PHONY: all clean install uninstall disp_panel power touchscreen

all: disp_panel touchscreen

disp_panel:
	$(MAKE) -C disp_panel

# imu:
# 	$(MAKE) -C imu

# power:
# 	$(MAKE) -C power

touchscreen:
	$(MAKE) -C touchscreen

install: all
	cd disp_panel && ./install.sh
	# cd imu && ./install.sh
	# cd power && ./install.sh
	cd touchscreen && ./install.sh

uninstall:
	cd disp_panel && ./uninstall.sh
	# cd imu && ./uninstall.sh
	# cd power && ./uninstall.sh
	cd touchscreen && ./uninstall.sh

clean:
	$(MAKE) -C disp_panel clean
	$(MAKE) -C imu clean
	$(MAKE) -C power clean
	$(MAKE) -C touchscreen clean
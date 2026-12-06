.DEFAULT_GOAL := ac792n_USBPods

.PHONY: all clean ac792n_USBPods clean_ac792n_USBPods flash_ac792n_USBPods

all: ac792n_USBPods

clean: clean_ac792n_USBPods

ac792n_USBPods:
	$(MAKE) -C apps/USBPods/board/wl83 firmware

clean_ac792n_USBPods:
	$(MAKE) -C apps/USBPods/board/wl83 clean

flash_ac792n_USBPods:
	$(MAKE) -C apps/USBPods/board/wl83 flash

PYTHON ?= python3
CROSS ?= arm-none-eabi-
HOST_CC ?= cc
BUILD ?= build
DIST ?= dist/$(VERSION)
VERSION := 0.1.1
CFILES := src/main.c src/morse.c src/lights.c

CFLAGS_ARM := -mcpu=cortex-m0plus -mthumb -Oz -std=c11 -ffreestanding \
              -fno-builtin -fno-common -fno-jump-tables -ffunction-sections -fdata-sections \
              -Wall -Wextra -Werror
CFLAGS_HOST := -O2 -std=c11 -Wall -Wextra -Werror -Wno-unused-function

.PHONY: all test test-thumb dist clean

all: $(BUILD)/MorseLight.app

$(BUILD):
	mkdir -p $@

$(BUILD)/MorseLight.elf: $(CFILES) src/morse.h src/lights.h sdk/app_api.h sdk/app.ld Makefile | $(BUILD)
	$(CROSS)gcc $(CFLAGS_ARM) -Isdk -Isrc -fstack-usage -nostdlib -nostartfiles \
	    -T sdk/app.ld -Wl,--defsym,APP_VMA=0x20000280 \
	    -Wl,--gc-sections,--build-id=none,--no-warn-rwx-segments,-Map=$(BUILD)/MorseLight.map \
	    $(CFILES) -o $@

$(BUILD)/MorseLight.bin: $(BUILD)/MorseLight.elf
	$(CROSS)objcopy -O binary $< $@

$(BUILD)/MorseLight.app: $(BUILD)/MorseLight.bin sdk/pack_app.py sdk/app_api.h sdk/app_overlay.h Makefile
	$(PYTHON) -I sdk/pack_app.py $< $@ --name 'Morse Light' --ver $(VERSION) --api-min 3 --vma 0x20000280

$(BUILD)/host/app_api.h: sdk/app_api.h tests/host_sdk.py
	$(PYTHON) -I tests/host_sdk.py $< $@

$(BUILD)/test_morse_light: tests/test_morse_light.c $(CFILES) src/morse.h src/lights.h $(BUILD)/host/app_api.h
	$(HOST_CC) $(CFLAGS_HOST) -DHOST_TEST -Isrc -I$(BUILD)/host $(CFILES) $< -o $@

$(BUILD)/abi.bin: tests/thumb_abi.c sdk/app_api.h | $(BUILD)
	$(CROSS)gcc -mcpu=cortex-m0plus -mthumb -std=c11 -Isdk -c $< -o $(BUILD)/abi.o
	$(CROSS)objcopy -O binary -j .abi_offsets $(BUILD)/abi.o $(BUILD)/abi.bin

test: $(BUILD)/MorseLight.app $(BUILD)/test_morse_light
	$(BUILD)/test_morse_light
	$(PYTHON) -I tests/check_app.py $(BUILD)/MorseLight.app $(BUILD)/MorseLight.elf $(BUILD)/MorseLight.bin --cross $(CROSS)
	$(CROSS)size -A $(BUILD)/MorseLight.elf

test-thumb: $(BUILD)/MorseLight.app $(BUILD)/abi.bin
	$(PYTHON) tests/test_thumb.py $(BUILD)

dist: $(BUILD)/MorseLight.app README.md
	mkdir -p $(DIST)
	cp $(BUILD)/MorseLight.app $(DIST)/MorseLight.app
	cp README.md $(DIST)/README.md
	$(PYTHON) -I -c 'import pathlib, zipfile; d = pathlib.Path("$(DIST)"); z = zipfile.ZipFile(d / "MorseLight-install.zip", "w", compression=zipfile.ZIP_DEFLATED); [z.write(p, p.name) for p in sorted(d.iterdir()) if p.name in ("MorseLight.app", "README.md")]; z.close()'
	cd $(DIST) && sha256sum MorseLight.app README.md MorseLight-install.zip > SHA256SUMS

clean:
	rm -rf $(BUILD)

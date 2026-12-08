CC ?= cc
CFLAGS ?= -Os -g -std=c99 -Wall -Wextra -Werror -ffunction-sections -fdata-sections
LDFLAGS ?= -static -Wl,--gc-sections
AOSP ?= ../tools/aosp-mkbootimg
SHA_SOURCE = $(AOSP)/libmincrypt/sha.c
SHA_FLAGS = -I$(AOSP)/include
PROGRESS = progress.c progress.h
MODEL = device-model.c firmware-boot.c sha256.c

UI ?= ../sources/ui
all: odr-device-identity odr-network odr-boot-slot odr-sd-card odr-api odr-kernel-pack odr-image-install odr-image-archive odr-backup odr-firmware-boot odr-nrf52 odr-gpt odr-screenshot odr-menu-edit odr-library odr-restore odr-history

all: odr-system-sd
test-system-layout: test-system-layout.c system-layout.c system-layout.h
	$(CC) $(CFLAGS) test-system-layout.c system-layout.c $(LDFLAGS) -o $@
odr-system-sd: system-sd.c system-layout.c system-layout.h image-store.c $(MODEL) kernel-image.c $(PROGRESS) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) system-sd.c system-layout.c image-store.c $(MODEL) kernel-image.c progress.c $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-gpt: gpt-migrate.c legacy-layout.c legacy-layout.h service-mode.c service-mode.h layout-check.c layout-check.h slot-storage.c slot-storage.h kernel-image.c kernel-image.h $(MODEL) $(SHA_SOURCE) firmware-media.c firmware-media.h
	$(CC) $(CFLAGS) $(SHA_FLAGS) gpt-migrate.c legacy-layout.c service-mode.c layout-check.c slot-storage.c kernel-image.c firmware-media.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-image-install: image-install.c image-store.c image-store.h slot-storage.c layout-check.c slot-storage.h config-file.c config-file.h bootconfig.c bootconfig.h $(MODEL) device-model.h kernel-image.c kernel-image.h $(SHA_SOURCE) $(PROGRESS)
	$(CC) $(CFLAGS) $(SHA_FLAGS) image-install.c image-store.c slot-storage.c layout-check.c config-file.c bootconfig.c $(MODEL) kernel-image.c progress.c $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-kernel-pack: kernel-pack.c kernel-image.c kernel-image.h $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) kernel-pack.c kernel-image.c $(SHA_SOURCE) $(LDFLAGS) -o $@

ARCHIVE_CFLAGS ?=
ARCHIVE_LIBS ?= -larchive -llzma -lbz2 -lz -lm
odr-image-archive: image-archive.c
	$(CC) $(CFLAGS) $(ARCHIVE_CFLAGS) image-archive.c $(LDFLAGS) $(ARCHIVE_LIBS) -o $@

odr-api: firmware.c firmware.h api.c service-mode.c service-mode.h rescue-update.c slot-storage.c kernel-image.c layout-check.c layout-check.h backup-name.c backup-name.h $(MODEL) device-model.h ota.c ota.h image-store.c image-store.h $(SHA_SOURCE) $(PROGRESS) firmware-media.c firmware-media.h
	$(CC) $(CFLAGS) $(SHA_FLAGS) -I$(UI) api.c service-mode.c rescue-update.c slot-storage.c kernel-image.c layout-check.c backup-name.c firmware.c firmware-media.c $(MODEL) ota.c image-store.c progress.c $(SHA_SOURCE) $(UI)/odr-state.c $(UI)/odr-bootconfig.c $(UI)/rescue-info.c $(LDFLAGS) -o $@

test-ota: test-ota.c ota.c ota.h $(SHA_SOURCE) $(PROGRESS)
	$(CC) $(CFLAGS) $(SHA_FLAGS) test-ota.c ota.c progress.c $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-sd-card: sd-card.c $(MODEL) device-model.h kernel-image.c kernel-image.h $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) sd-card.c $(MODEL) kernel-image.c $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-boot-slot: boot-slot.c menu-repair.c bootconfig.c bootconfig.h kernel-image.c kernel-image.h $(MODEL) device-model.h slot-storage.c layout-check.c slot-storage.h config-file.c config-file.h $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) boot-slot.c menu-repair.c bootconfig.c kernel-image.c $(MODEL) slot-storage.c layout-check.c config-file.c $(SHA_SOURCE) $(LDFLAGS) -o $@

test-bootconfig: test-bootconfig.c bootconfig.c bootconfig.h
	$(CC) $(CFLAGS) test-bootconfig.c bootconfig.c $(LDFLAGS) -o $@

test-kernel-image: test-kernel-image.c kernel-image.c kernel-image.h $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) test-kernel-image.c kernel-image.c $(SHA_SOURCE) $(LDFLAGS) -o $@

check: test-device-identity test-network test-bootconfig test-kernel-image test-ota test-firmware test-nrf52 test-backup-name test-menu-edit test-library test-history
	./test-device-identity
	./test-network
	./test-bootconfig
	./test-kernel-image
	./test-ota
	./test-firmware
	./test-nrf52
	./test-backup-name

.PHONY: all check

test-legacy: test-legacy.c gpt-migrate.c legacy-layout.c service-mode.c layout-check.c slot-storage.c kernel-image.c $(MODEL) $(SHA_SOURCE) firmware-media.c firmware-media.h
	$(CC) $(CFLAGS) $(SHA_FLAGS) test-legacy.c legacy-layout.c service-mode.c layout-check.c slot-storage.c kernel-image.c firmware-media.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

test-backup-name: test-backup-name.c backup-name.c backup-name.h
	$(CC) $(CFLAGS) test-backup-name.c backup-name.c $(LDFLAGS) -o $@

odr-backup: backup.c backup-stage.h $(MODEL) slot-storage.c layout-check.c $(PROGRESS)
	$(CC) $(CFLAGS) $(ARCHIVE_CFLAGS) backup.c $(MODEL) slot-storage.c layout-check.c progress.c $(LDFLAGS) $(ARCHIVE_LIBS) -o $@

odr-firmware-boot: firmware-boot-main.c firmware-boot.h $(MODEL) slot-storage.c layout-check.c firmware-media.c firmware-media.h
	$(CC) $(CFLAGS) firmware-boot-main.c firmware-media.c $(MODEL) slot-storage.c layout-check.c $(LDFLAGS) -o $@

odr-nrf52: nrf52.c $(MODEL) $(PROGRESS) firmware-media.c firmware-media.h slot-storage.c layout-check.c
	$(CC) $(CFLAGS) nrf52.c $(MODEL) progress.c firmware-media.c slot-storage.c layout-check.c $(LDFLAGS) -o $@

test-firmware: test-firmware.c firmware.c rescue-update.c kernel-image.c ota.c sha256.c $(PROGRESS) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) test-firmware.c firmware.c rescue-update.c kernel-image.c ota.c sha256.c progress.c $(SHA_SOURCE) $(LDFLAGS) -o $@

test-firmware-boot: test-firmware-boot.c firmware-boot.c sha256.c
	$(CC) $(CFLAGS) test-firmware-boot.c firmware-boot.c sha256.c $(LDFLAGS) -o $@

test-nrf52: test-nrf52.c nrf52.c $(MODEL) $(PROGRESS) firmware-media.c firmware-media.h slot-storage.c layout-check.c
	$(CC) $(CFLAGS) -Wno-unused-function test-nrf52.c $(MODEL) progress.c firmware-media.c slot-storage.c layout-check.c $(LDFLAGS) -o $@

odr-network: network-link.c network-policy.h
	$(CC) $(CFLAGS) network-link.c $(LDFLAGS) -o $@

test-network: test-network.c network-policy.h
	$(CC) $(CFLAGS) test-network.c $(LDFLAGS) -o $@

odr-device-identity: device-identity.c
	$(CC) $(CFLAGS) device-identity.c $(LDFLAGS) -o $@

odr-screenshot: screenshot.c
	$(CC) $(CFLAGS) screenshot.c $(LDFLAGS) -o $@

odr-menu-edit: menu-edit.c config-file.c config-file.h slot-storage.c slot-storage.h layout-check.c layout-check.h $(MODEL) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) menu-edit.c config-file.c slot-storage.c layout-check.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-library: library.c data-store.c data-store.h slot-storage.c slot-storage.h layout-check.c layout-check.h $(MODEL) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) library.c data-store.c slot-storage.c layout-check.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-restore: restore.c slot-storage.c slot-storage.h layout-check.c layout-check.h kernel-image.c kernel-image.h $(MODEL) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) restore.c slot-storage.c layout-check.c kernel-image.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

odr-history: history.c data-store.c data-store.h slot-storage.c slot-storage.h layout-check.c layout-check.h $(MODEL) $(SHA_SOURCE)
	$(CC) $(CFLAGS) $(SHA_FLAGS) history.c data-store.c slot-storage.c layout-check.c $(MODEL) $(SHA_SOURCE) $(LDFLAGS) -o $@

test-history: odr-history
	sh test-history.sh ./odr-history

test-library: odr-library
	sh test-library.sh ./odr-library

test-menu-edit: odr-menu-edit
	sh test-menu-edit.sh ./odr-menu-edit

test-device-identity: test-device-identity.c device-identity.c
	$(CC) $(CFLAGS) -Wno-unused-function test-device-identity.c $(LDFLAGS) -o $@

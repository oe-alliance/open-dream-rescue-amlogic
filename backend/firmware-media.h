/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_FIRMWARE_MEDIA_H
#define ODR_FIRMWARE_MEDIA_H
#include "firmware-boot.h"

#define ODR_LEGACY_BOOT_BYTES (4U * 1024 * 1024)
enum odr_boot_state { BOOT_UNREADABLE, BOOT_UNKNOWN, BOOT_WRONG_MODEL, BOOT_EMPTY, BOOT_OLD, BOOT_CURRENT };
struct odr_boot_media {
	int disk, boot;
	char disk_name[32], boot_name[40], cid[33];
	bool legacy;
	size_t boot_bytes;
	enum odr_boot_state legacy_state, boot_state;
	struct odr_bootloader_identity boot_id, legacy_id;
};
const char *odr_boot_media_open(struct odr_boot_media *m, const char *model, const char *expected_cid);
void odr_boot_media_close(struct odr_boot_media *m);
void odr_boot_media_inspect(struct odr_boot_media *m, const char *model);
bool odr_boot_media_current(const struct odr_boot_media *m);
const char *odr_boot_media_blocker(const struct odr_boot_media *m);
const char *odr_boot_media_label(const struct odr_boot_media *m);
const char *odr_gpt_firmware_blocker(const struct odr_boot_media *m, const char *model, const char *fp);
int odr_open_boot_device(const char *name, int flags);
const char *odr_boot_area_label(enum odr_boot_state state);
const char *odr_boot_media_install(struct odr_boot_media *m, const char *model, const char *file,
                                  int boot_backup, int legacy_backup, bool hardware);
#endif

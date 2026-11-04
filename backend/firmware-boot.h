/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_FIRMWARE_BOOT_H
#define ODR_FIRMWARE_BOOT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Recognition is restricted to supplied Dream u-boot.env SHA-256 identities.
 * It is not signature verification or an authorization to write new images. */
struct odr_bootloader_identity { char model[16], sha256[65]; size_t size; bool current; };
bool odr_bootloader_identify_fd(int fd, struct odr_bootloader_identity *identity);
bool odr_bootloader_model_fd(int fd, char model[16]);
bool odr_bootloader_payload(const char *path, const char *model, uint8_t **bytes, size_t *length);
bool odr_bootloader_matches(int fd, const uint8_t *bytes, size_t length);
/* Used by the guarded hardware CLI and file-only regression tests. The caller
 * supplies exclusive descriptors and a new, empty backup file. */
bool odr_bootloader_replace(int fd, const uint8_t *bytes, size_t length,
                           int backup, size_t capacity, bool block_device);
bool odr_bootloader_write_verified(int fd, size_t offset, const uint8_t *bytes, size_t length,
                                  int backup, size_t capacity, bool block_device);
bool odr_bootloader_force_ro(const char *path, const char *value);
#endif

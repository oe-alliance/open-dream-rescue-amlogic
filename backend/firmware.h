/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_FIRMWARE_H
#define ODR_FIRMWARE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define ODR_FIRMWARE_MAX 2
struct odr_firmware {
	char id[41], type[24], version[32], sha256[65], url[2048];
	uint64_t bytes;
};
int odr_firmware_parse(const char *text, size_t length, struct odr_firmware entries[ODR_FIRMWARE_MAX], char *error, size_t error_size);
int odr_recovery_parse(const char *text, size_t length, struct odr_firmware entries[ODR_FIRMWARE_MAX], char *error, size_t error_size);
bool odr_firmware_checksum(const char *file, const struct odr_firmware *entry);
#endif

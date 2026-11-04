/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_OTA_H
#define ODR_OTA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define ODR_OTA_MAX 64
struct odr_ota_entry { char id[41], name[128], url[2048]; };
int odr_ota_parse(const char *text, size_t length, struct odr_ota_entry entries[ODR_OTA_MAX], char *error, size_t error_size);
bool odr_http_url(const char *url);
bool odr_http_download(const char *url, const char *output, uint64_t limit, char *error, size_t error_size);
#endif

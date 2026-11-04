/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_CONFIG_FILE_H
#define ODR_CONFIG_FILE_H
#include <stdbool.h>
#include <stddef.h>
int odr_config_load(const char *path, char *buffer, size_t capacity);
bool odr_config_save(const char *directory, const char *name, const char *data, size_t size);
#endif

/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_BOOTCONFIG_H
#define ODR_BOOTCONFIG_H
#include <stddef.h>
/* Select an existing unambiguous eMMC kernel entry. No commands are executed. */
int odr_bootconfig_select(const char *input, size_t length, unsigned int partition, const char *root,
                         char *output, size_t capacity, char *error, size_t error_size);
/* Replace a slot's title and canonical command, preserving boot defaults. */
int odr_bootconfig_install(const char *input, size_t length, unsigned int partition, const char *root, const char *title,
                          char *output, size_t capacity, char *error, size_t error_size);
#endif

/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_KERNEL_IMAGE_H
#define ODR_KERNEL_IMAGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool odr_kernel_image(const uint8_t *bytes, size_t size, const char *model,
                      const char *root, char *error, size_t error_size);
bool odr_kernel_file(const char *file, const char *model, const char *root,
                     char *error, size_t error_size);
#endif

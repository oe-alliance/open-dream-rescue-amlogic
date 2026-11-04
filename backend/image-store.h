/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_IMAGE_STORE_H
#define ODR_IMAGE_STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
struct odr_image {
	char id[7], directory[128], model[16], profile[16], name[128];
	uint64_t expanded;
};
uint64_t odr_image_limit(void);
bool odr_image_begin(struct odr_image *image, const char *name);
bool odr_image_receive(const struct odr_image *image, uint64_t size, char *error, size_t error_size);
bool odr_image_prepare(struct odr_image *image, const char *model);
bool odr_image_current(struct odr_image *image);
void odr_image_discard(const struct odr_image *image);
#endif

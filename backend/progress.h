/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_PROGRESS_H
#define ODR_PROGRESS_H
#include <stdint.h>
struct odr_progress {
	char id[33], phase[24];
	uint64_t start_ms, last_ms;
};
void odr_progress_begin(struct odr_progress *progress, const char *phase, uint64_t total);
void odr_progress_update(struct odr_progress *progress, uint64_t done, uint64_t total);
uint64_t odr_http_content_length(const char *headers);
#endif

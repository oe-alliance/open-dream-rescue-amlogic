/* SPDX-License-Identifier: GPL-3.0-only
 * Short-lived access to the internal dreambox-data partition. Helpers mount
 * it only for the duration of one small operation and never expose it to the
 * rescue web server as a directory. */
#ifndef ODR_DATA_STORE_H
#define ODR_DATA_STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct odr_data_store {
	char root[4096];
	char device[64];
	char mountpoint[64];
	bool mounted;
};

bool odr_data_open(struct odr_data_store *store, bool write, char *error, size_t error_size);
bool odr_data_close(struct odr_data_store *store, char *error, size_t error_size);
bool odr_data_path(const struct odr_data_store *store, const char *relative, char *path, size_t path_size);
bool odr_data_copy(const char *source, const char *target, uint64_t limit, char *error, size_t error_size);
#endif

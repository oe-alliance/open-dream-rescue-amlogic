/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_SLOT_STORAGE_H
#define ODR_SLOT_STORAGE_H
#include <stdbool.h>
#include <sys/stat.h>
#include <sys/types.h>
bool odr_storage_mounted(dev_t device);
int odr_rescue_open(const char *cid, bool update);
#ifdef ODR_IMAGE_INSTALLER
int odr_running_rescue_open(const char *cid,bool update);
#endif
bool odr_storage_device(const char *name, struct stat *result);
bool odr_slot_discover(const char *slot, unsigned int *partition, char data[64], char model[16]);
bool odr_menu_discover(const char *slot, unsigned int *partition, char data[64], char model[16]);
/* Factory Dream MPT only. Read-only inspection is also permitted from SD. */
bool odr_legacy_discover(bool inspect, char model[16], char cid[33]);
bool odr_legacy_kernel(const char *image, bool write_image);
#endif

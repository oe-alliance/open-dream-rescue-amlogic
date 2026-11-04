/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_BACKUP_NAME_H
#define ODR_BACKUP_NAME_H
#include <stdbool.h>
#include <time.h>
#define ODR_BACKUP_NAME_SIZE 192
bool odr_backup_name(char output[ODR_BACKUP_NAME_SIZE],const char *model,unsigned int slot,const char *label,const char *kind,time_t when);
#endif

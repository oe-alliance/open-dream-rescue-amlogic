/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_RESCUE_UPDATE_H
#define ODR_RESCUE_UPDATE_H
#include "firmware.h"
bool odr_rescue_image(const char *file,const char *model,const char *vendor,const struct odr_firmware *entry);
bool odr_rescue_same(int fd,const struct odr_firmware *entry);
bool odr_rescue_replace(int fd,int source,uint64_t length,const char *sha256);
#endif

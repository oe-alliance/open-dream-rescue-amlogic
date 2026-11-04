/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_SYSTEM_LAYOUT_H
#define ODR_SYSTEM_LAYOUT_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define ODR_SYSTEM_SLOTS 8
struct odr_sd_layout { uint32_t signature,fat,extended,limit,count,ebr[8],root[8],size[8]; };
bool odr_sd_layout(struct odr_sd_layout *p,uint64_t sectors,unsigned count,uint32_t signature);
void odr_sd_mbr(const struct odr_sd_layout *p,unsigned char sector[512]);
void odr_sd_ebr(const struct odr_sd_layout *p,unsigned i,unsigned char sector[512]);
bool odr_sd_dtb(unsigned char *dt,size_t length);
bool odr_sd_boot_script(const char *model,unsigned slot,uint32_t signature,const char *path);
#endif

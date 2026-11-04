/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_LEGACY_LAYOUT_H
#define ODR_LEGACY_LAYOUT_H
#include <stdbool.h>
#include <stdint.h>
#define ODR_HEAD_BYTES (34*512)
#define ODR_TAIL_BYTES (33*512)
#define ODR_ROOT_MIB 244ULL
#define ODR_ROOT_SIZE_MIB 4096ULL
#define ODR_DATA_MIB 4348ULL
/* Both descriptors are read-only inputs here. Produce the verified USER
 * area prefix, never write to either boot hardware partition. */
const char *odr_legacy_plan(int disk,int boot0,uint64_t bytes,unsigned char head[ODR_HEAD_BYTES]);
#endif

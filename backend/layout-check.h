/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_LAYOUT_CHECK_H
#define ODR_LAYOUT_CHECK_H
#include <stdbool.h>
#include <stdint.h>
/* Read-only. Supports the 512-byte sectors and 128 x 128 entries of the
 * Dream layout. Unsupported or divergent copies never count as healthy. */
const char *odr_check_layout(int fd, uint64_t sectors, bool legacy_nodes);
#endif

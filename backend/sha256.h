/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_SHA256_H
#define ODR_SHA256_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
void odr_sha256_bytes(const uint8_t *bytes, size_t length, char hex[65]);
bool odr_sha256_fd(int fd, off_t offset, uint64_t length, char hex[65]);
#endif

/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_SERVICE_MODE_H
#define ODR_SERVICE_MODE_H
#include <stdbool.h>
#include <stdio.h>
bool odr_service_code(FILE *identity, const char *digits);
bool odr_service_unlock(const char *digits);
bool odr_service_active(const char *expected_emmc);
#endif

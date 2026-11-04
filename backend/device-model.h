/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef ODR_DEVICE_MODEL_H
#define ODR_DEVICE_MODEL_H
#include <stdbool.h>
/* Identify a reported model, or an exact known installed Dream boot payload.
 * This is compatibility identification, not a Secure Boot verification. */
bool odr_device_model(char model[16]);
#endif
